#include "tty_clip.h"

#include <stdlib.h>
#include <string.h>

/* ── base64 (standard alphabet, '=' padding) ────────────────────────── */

static const char B64_ALPHABET[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static int b64_value(uint8_t c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static size_t b64_encode_len(size_t n)
{
    return (n + 2) / 3 * 4;
}

static void b64_encode(const uint8_t *src, size_t n, char *dst)
{
    size_t i = 0, o = 0;
    while (i + 3 <= n) {
        uint32_t v = (uint32_t)src[i] << 16 | (uint32_t)src[i + 1] << 8
                   | src[i + 2];
        dst[o++] = B64_ALPHABET[(v >> 18) & 63];
        dst[o++] = B64_ALPHABET[(v >> 12) & 63];
        dst[o++] = B64_ALPHABET[(v >> 6) & 63];
        dst[o++] = B64_ALPHABET[v & 63];
        i += 3;
    }
    size_t rest = n - i;
    if (rest == 1) {
        uint32_t v = (uint32_t)src[i] << 16;
        dst[o++] = B64_ALPHABET[(v >> 18) & 63];
        dst[o++] = B64_ALPHABET[(v >> 12) & 63];
        dst[o++] = '=';
        dst[o++] = '=';
    } else if (rest == 2) {
        uint32_t v = (uint32_t)src[i] << 16 | (uint32_t)src[i + 1] << 8;
        dst[o++] = B64_ALPHABET[(v >> 18) & 63];
        dst[o++] = B64_ALPHABET[(v >> 12) & 63];
        dst[o++] = B64_ALPHABET[(v >> 6) & 63];
        dst[o++] = '=';
    }
}

/* Strict decode: '=' only as the tail pad, length ≡ 0 mod 4. */
static bool b64_decode(const char *src, size_t n, uint8_t **out, size_t *out_len)
{
    if (n == 0) {
        *out = NULL;
        *out_len = 0;
        return true;
    }
    if (n % 4 != 0) return false;
    size_t pads = 0;
    if (src[n - 1] == '=') pads++;
    if (src[n - 2] == '=') pads++;
    if (pads == 2 && n >= 4 && src[n - 3] == '=') return false;
    size_t cap = n / 4 * 3;
    uint8_t *dst = (uint8_t *)malloc(cap ? cap : 1);
    if (!dst) return false;
    size_t o = 0;
    for (size_t i = 0; i < n; i += 4) {
        int q[4];
        for (int k = 0; k < 4; k++) {
            size_t j = i + (size_t)k;
            if (src[j] == '=') {
                if (j + 1 < n && src[j + 1] != '=') {
                    free(dst);
                    return false;   /* pad only at the tail */
                }
                q[k] = 0;
            } else {
                q[k] = b64_value((uint8_t)src[j]);
                if (q[k] < 0) {
                    free(dst);
                    return false;
                }
            }
        }
        uint32_t v = (uint32_t)q[0] << 18 | (uint32_t)q[1] << 12
                   | (uint32_t)q[2] << 6 | (uint32_t)q[3];
        dst[o++] = (uint8_t)(v >> 16);
        if (!(i + 4 == n && pads == 2)) dst[o++] = (uint8_t)(v >> 8);
        if (!(i + 4 == n && pads >= 1)) dst[o++] = (uint8_t)v;
    }
    *out = dst;
    *out_len = o;
    return true;
}

/* ── OSC 52 codec ───────────────────────────────────────────────────── */

uint8_t *tty_clip_osc52_encode(const uint8_t *text, size_t len, char sel,
                               bool query, size_t *out_len)
{
    size_t b64_len = query ? 1 : b64_encode_len(len);
    size_t cap = 8 + 1 + 1 + b64_len + 2;   /* ESC]52;c;<b64> + ST */
    uint8_t *p = (uint8_t *)malloc(cap);
    if (!p) return NULL;
    size_t o = 0;
    p[o++] = 0x1B;
    p[o++] = ']';
    p[o++] = '5';
    p[o++] = '2';
    p[o++] = ';';
    p[o++] = (uint8_t)sel;
    p[o++] = ';';
    if (query) {
        p[o++] = '?';
    } else {
        char *b = (char *)p + o;
        b64_encode(text, len, b);
        o += b64_len;
    }
    p[o++] = 0x1B;
    p[o++] = '\\';
    *out_len = o;
    return p;
}

TtyClipOscStatus tty_clip_osc52_decode(const uint8_t *seq, size_t len,
                                       uint8_t **out, size_t *out_len,
                                       char *out_sel)
{
    *out = NULL;
    *out_len = 0;
    if (len < 8) return TTY_CLIP_OSC_INVALID;
    if (seq[0] != 0x1B || seq[1] != ']' || seq[2] != '5' || seq[3] != '2'
        || seq[4] != ';')
        return TTY_CLIP_OSC_INVALID;
    size_t tail = 0;
    if (len >= 2 && seq[len - 2] == 0x1B && seq[len - 1] == '\\') tail = 2;
    else if (seq[len - 1] == 0x07) tail = 1;
    else return TTY_CLIP_OSC_INVALID;
    if (len < 7 + tail) return TTY_CLIP_OSC_INVALID;
    *out_sel = (char)seq[5];
    if (seq[6] != ';') return TTY_CLIP_OSC_INVALID;
    const char *b64 = (const char *)seq + 7;
    size_t b64_len = len - 7 - tail;
    if (b64_len == 1 && b64[0] == '?') return TTY_CLIP_OSC_REFUSED;
    if (b64_len == 0) return TTY_CLIP_OSC_EMPTY;
    return b64_decode(b64, b64_len, out, out_len) ? TTY_CLIP_OSC_OK
                                                  : TTY_CLIP_OSC_INVALID;
}

/* ── in-session store (BrdEditEnv seam) ─────────────────────────────── */

void tty_clip_store_init(BrdTtyClipStore *c)
{
    memset(c, 0, sizeof *c);
}

void tty_clip_store_close(BrdTtyClipStore *c)
{
    free(c->bytes);
    memset(c, 0, sizeof *c);
}

bool tty_clip_get(void *ud, uint8_t **out_bytes, uint32_t *out_len,
                  bool *out_column)
{
    BrdTtyClipStore *c = (BrdTtyClipStore *)ud;
    if (!c->has) return false;              /* nothing ever stored */
    *out_column = c->column;
    *out_len = c->len;
    *out_bytes = NULL;
    if (c->len) {
        *out_bytes = (uint8_t *)malloc(c->len);
        if (!*out_bytes) return false;
        memcpy(*out_bytes, c->bytes, c->len);
    }
    return true;
}

bool tty_clip_set(void *ud, const uint8_t *bytes, uint32_t len, bool column)
{
    BrdTtyClipStore *c = (BrdTtyClipStore *)ud;
    free(c->bytes);
    c->bytes  = NULL;
    c->len    = 0;
    c->column = column;
    c->has    = true;
    if (len) {
        c->bytes = (uint8_t *)malloc(len);
        if (!c->bytes) return false;
        memcpy(c->bytes, bytes, len);
        c->len = len;
    }
    return true;
}

static size_t g_osc52_max;

bool tty_clip_osc52_publish_ok(size_t len)
{
    size_t lim = g_osc52_max ? g_osc52_max : TTY_CLIP_OSC52_MAX_BYTES;
    return len <= lim;
}

void tty_clip_debug_set_osc52_max(size_t max)
{
    g_osc52_max = max;
}
