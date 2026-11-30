#include "brd_clip.h"

#include <stdlib.h>
#include <string.h>

#include "brd_oom.h"
#include "brd_sesc.h"
#include "diag/brd_json_dom.h"

/* The column marker is a small object; a larger payload is not ours. */
#define BRD_CLIP_VSCODE_MAX 65536u

typedef struct {
    uint8_t *p;
    uint32_t len, cap;
} ClipBuf;

static bool cb_reserve(ClipBuf *b, uint32_t extra)
{
    if (b->len + extra <= b->cap) return true;
    uint32_t cap = b->cap ? b->cap : 128;
    while (cap < b->len + extra) cap *= 2;
    uint8_t *p = (uint8_t *)realloc(b->p, cap);
    if (!p) {
        brd_oom_report("malloc", "brd_clip.reserve", cap, NULL);
        return false;
    }
    b->p = p;
    b->cap = cap;
    return true;
}

static bool cb_add(ClipBuf *b, const void *p, uint32_t n)
{
    if (!n) return true;
    if (!cb_reserve(b, n)) return false;
    memcpy(b->p + b->len, p, n);
    b->len += n;
    return true;
}

static bool cb_ch(ClipBuf *b, char c)
{
    return cb_add(b, &c, 1);
}

static bool cb_cp(ClipBuf *b, uint32_t cp)
{
    uint8_t u[4];
    int n = brd_sesc_put_cp(u, cp);
    if (n <= 0) {
        static const uint8_t repl[3] = { 0xEF, 0xBF, 0xBD };
        return cb_add(b, repl, 3);
    }
    return cb_add(b, u, (uint32_t)n);
}

static bool eol_bytes(BrdEol eol, uint8_t out[2], uint32_t *n)
{
    if (eol == BRD_EOL_CRLF) {
        out[0] = '\r';
        out[1] = '\n';
        *n = 2;
    } else if (eol == BRD_EOL_CR) {
        out[0] = '\r';
        *n = 1;
    } else {
        out[0] = '\n';
        *n = 1;
    }
    return true;
}

/* One step over the internal stream: the codepoint, its byte length in
 * the stream, and whether it is a line separator. The separator rule is
 * the paste-segment one: a CRLF pair counts once. */
typedef struct {
    uint32_t cp;
    uint32_t step;
    bool sep;
} ClipStep;

static ClipStep clip_step(const uint8_t *bytes, uint32_t len, uint32_t off)
{
    ClipStep s;
    s.cp = brd_sesc_cp_at(bytes + off, len - off);
    uint32_t n = brd_sesc_seq_len(bytes + off, len - off);
    s.step = n > 0 ? n : 1;
    s.sep = s.cp == 0x0Du || s.cp == 0x0Au;
    if (s.sep && s.cp == 0x0Du && off + s.step < len
        && bytes[off + s.step] == 0x0Au)
        s.step += 1;
    if (s.cp >= 0xD800u && s.cp <= 0xDFFFu) s.cp = 0xFFFDu;
    return s;
}

bool brd_clip_external_bytes(const uint8_t *bytes, uint32_t len, BrdEol eol,
                             uint8_t **out, uint32_t *out_len)
{
    *out = NULL;
    *out_len = 0;
    if (!bytes || len == 0) return true;
    uint8_t eolb[2];
    uint32_t eoln = 0;
    eol_bytes(eol, eolb, &eoln);
    ClipBuf b = {0};
    uint32_t off = 0;
    while (off < len) {
        ClipStep s = clip_step(bytes, len, off);
        bool ok = s.sep ? cb_add(&b, eolb, eoln) : cb_cp(&b, s.cp);
        if (!ok) {
            free(b.p);
            return false;
        }
        off += s.step;
    }
    *out = b.p;
    *out_len = b.len;
    return true;
}

static bool cj_string_char(ClipBuf *b, uint32_t cp)
{
    if (cp == '"' || cp == '\\')
        return cb_ch(b, '\\') && cb_ch(b, (char)cp);
    if (cp < 0x20u) {
        static const char hex[] = "0123456789abcdef";
        char esc[6] = { '\\', 'u', '0', '0', 0, 0 };
        esc[4] = hex[(cp >> 4) & 0xFu];
        esc[5] = hex[cp & 0xFu];
        return cb_add(b, esc, 6);
    }
    return cb_cp(b, cp);
}

bool brd_clip_vscode_json(const uint8_t *bytes, uint32_t len,
                          uint8_t **out, uint32_t *out_len)
{
    *out = NULL;
    *out_len = 0;
    static const char head[] =
        "{\"version\":1,\"isFromEmptySelection\":false,\"isBlock\":true,"
        "\"multicursorText\":[";
    static const char tail[] = "],\"mode\":null}";
    ClipBuf b = {0};
    bool ok = cb_add(&b, head, (uint32_t)(sizeof head - 1));
    uint32_t off = 0;
    uint32_t row = 0;
    /* An empty payload still carries one (empty) row, like the Win32
     * builder always did. */
    for (;;) {
        if (row++ && !(ok = cb_ch(&b, ','))) break;
        if (!(ok = cb_ch(&b, '"'))) break;
        while (ok && off < len) {
            ClipStep s = clip_step(bytes, len, off);
            if (s.sep) break;
            ok = cj_string_char(&b, s.cp);
            off += s.step;
        }
        if (!ok) break;
        if (!(ok = cb_ch(&b, '"'))) break;
        if (off >= len) break;
        off += clip_step(bytes, len, off).step;
    }
    if (ok) ok = cb_add(&b, tail, (uint32_t)(sizeof tail - 1));
    if (!ok) {
        free(b.p);
        return false;
    }
    *out = b.p;
    *out_len = b.len;
    return true;
}

bool brd_clip_vscode_is_block(const uint8_t *json, uint32_t len)
{
    if (!json || len == 0 || len > BRD_CLIP_VSCODE_MAX) return false;
    BrdJsonDom *dom = NULL;
    bool block = false;
    if (brd_json_dom_parse((const char *)json, len, &dom)) {
        BrdJsonNode ver = brd_json_member(dom, 0, "version");
        BrdJsonNode blk = brd_json_member(dom, 0, "isBlock");
        if (brd_json_type(dom, ver) == BRD_JSON_NUMBER
            && brd_json_num(dom, ver) == 1.0
            && brd_json_type(dom, blk) == BRD_JSON_BOOL
            && brd_json_bool(dom, blk))
            block = true;
        brd_json_dom_free(dom);
    }
    return block;
}
