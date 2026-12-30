#include "tty_decode.h"

#include <stdlib.h>
#include <string.h>

/*
 * Decode rules (docs/notes/plan_tty_t2_2026-11-20.md §1):
 *  - everything the parser cannot account for is handed up as TEXT —
 *    garbage must never swallow printable text;
 *  - C0 control letters normalize to TEXT + MOD_CTRL with the lowercase
 *    letter, the same shape kitty CSI u reports; \x08 is BACKSPACE+CTRL,
 *    \x7f plain BACKSPACE;
 *  - a bare ESC resolves only through tty_decode_flush (the caller owns
 *    the read-timeout decision);
 *  - an ESC ESC pair in one feed is two presses, not an Alt prefix;
 *  - a UTF-8 sequence split by a read boundary is held until its tail
 *    arrives, so a lead byte never reaches the core alone;
 *  - inside bracketed paste no sequence is parsed until the 201~ closer
 *    (matched even when split across feeds, via the held prefix);
 *  - an X10 mouse report (CSI M + three payload bytes) is dropped whole:
 *    the app asks for SGR, so the payload is never typed text;
 *  - the OSC 52 clipboard response is the one owning event: its bytes
 *    are malloc'd and travel with the event.
 */

#define BRD_TTY_OSC_MAX (8u * 1024u * 1024u)   /* clipboard round-trip cap */

static const char PASTE_END_SEQ[6] = { 0x1B, '[', '2', '0', '1', '~' };

void tty_decode_init(BrdTtyDecode *d)
{
    memset(d, 0, sizeof *d);
}

void tty_decode_close(BrdTtyDecode *d)
{
    for (uint32_t i = 0; i < d->ev_count; i++) {
        BrdTtyEvent *ev = &d->ev[(d->ev_head + i) % d->ev_cap];
        if (ev->owned) free((void *)ev->bytes);
    }
    free(d->ev);
    d->ev = NULL;
    d->ev_cap = 0;
    d->ev_head = 0;
    d->ev_count = 0;
    free(d->osc_buf);
    d->osc_buf = NULL;
}

/* ── event queue ────────────────────────────────────────────────────── */

static bool ev_grow(BrdTtyDecode *d)
{
    uint32_t cap = d->ev_cap ? d->ev_cap * 2 : BRD_TTY_DEC_EVENT_INIT;
    if (cap > BRD_TTY_DEC_EVENT_MAX) cap = BRD_TTY_DEC_EVENT_MAX;
    if (d->ev_cap >= cap) return false;
    BrdTtyEvent *ev = (BrdTtyEvent *)malloc((size_t)cap * sizeof *ev);
    if (!ev) return false;
    for (uint32_t i = 0; i < d->ev_count; i++)
        ev[i] = d->ev[(d->ev_head + i) % d->ev_cap];
    free(d->ev);
    d->ev = ev;
    d->ev_cap = cap;
    d->ev_head = 0;
    return true;
}

static void ev_push(BrdTtyDecode *d, const BrdTtyEvent *ev)
{
    if (d->ev_count >= d->ev_cap && !ev_grow(d)) {
        if (ev->owned) free((void *)ev->bytes);   /* nobody would free it */
        return;   /* caller drains */
    }
    d->ev[(d->ev_head + d->ev_count) % d->ev_cap] = *ev;
    d->ev_count++;
}

static void ev_text_slice(BrdTtyDecode *d, const uint8_t *bytes, uint32_t len,
                          uint32_t mods)
{
    BrdTtyEvent ev = { .kind = BRD_TTY_EV_TEXT, .mods = mods,
                       .bytes = bytes, .len = len };
    ev_push(d, &ev);
}

/* A scalar assembled from decoder state: carried inline, so the event
 * does not point into the reusable hold buffer. */
static void ev_text_inline(BrdTtyDecode *d, const uint8_t *bytes,
                           uint32_t len, uint32_t mods)
{
    BrdTtyEvent ev = { .kind = BRD_TTY_EV_TEXT, .mods = mods,
                       .utf8_len = len };
    memcpy(ev.utf8, bytes, len);
    ev_push(d, &ev);
}

/* Paste content between EV_PASTE_BEGIN and EV_PASTE_END; borrowed from
 * the feed like TEXT. */
static void ev_paste_slice(BrdTtyDecode *d, const uint8_t *bytes,
                           uint32_t len)
{
    BrdTtyEvent ev = { .kind = BRD_TTY_EV_PASTE, .bytes = bytes,
                       .len = len };
    ev_push(d, &ev);
}

static void ev_text_cp(BrdTtyDecode *d, uint32_t cp, uint32_t mods)
{
    if (cp == 0 || (cp >= 0xD800u && cp <= 0xDFFFu) || cp > 0x10FFFFu)
        return;
    BrdTtyEvent ev = { .kind = BRD_TTY_EV_TEXT, .mods = mods };
    if (cp < 0x80) {
        ev.utf8[0] = (uint8_t)cp;
        ev.utf8_len = 1;
    } else if (cp < 0x800) {
        ev.utf8[0] = (uint8_t)(0xC0 | (cp >> 6));
        ev.utf8[1] = (uint8_t)(0x80 | (cp & 0x3F));
        ev.utf8_len = 2;
    } else if (cp < 0x10000) {
        ev.utf8[0] = (uint8_t)(0xE0 | (cp >> 12));
        ev.utf8[1] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F));
        ev.utf8[2] = (uint8_t)(0x80 | (cp & 0x3F));
        ev.utf8_len = 3;
    } else {
        ev.utf8[0] = (uint8_t)(0xF0 | (cp >> 18));
        ev.utf8[1] = (uint8_t)(0x80 | ((cp >> 12) & 0x3F));
        ev.utf8[2] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F));
        ev.utf8[3] = (uint8_t)(0x80 | (cp & 0x3F));
        ev.utf8_len = 4;
    }
    ev_push(d, &ev);
}

static void ev_key(BrdTtyDecode *d, BrdTtyKey key, uint32_t mods)
{
    BrdTtyEvent ev = { .kind = BRD_TTY_EV_KEY, .key = key, .mods = mods };
    ev_push(d, &ev);
}

/* ── CSI dispatch ───────────────────────────────────────────────────── */

/* Parse the k-th (1-based) parameter; false when missing. Sub-params
 * after ':' cut the value (kitty alternate keys are ignored). */
static bool csi_param(const uint8_t *p, uint32_t len, int k, uint32_t *out)
{
    uint32_t v = 0;
    bool have = false;
    int idx = 1;
    for (uint32_t i = 0; i < len; i++) {
        uint8_t c = p[i];
        if (c == ';') {
            if (idx == k) { *out = v; return have; }
            idx++;
            v = 0;
            have = false;
        } else if (c == ':') {
            if (idx == k) { *out = v; return have; }
        } else if (c >= '0' && c <= '9') {
            if (idx == k) {
                uint32_t d = (uint32_t)(c - '0');
                if (v > (0xFFFFFFFFu - d) / 10u) v = 0xFFFFFFFFu;
                else v = v * 10u + d;
                have = true;
            }
        }
    }
    if (idx == k) { *out = v; return have; }
    return false;
}

/* xterm: the modifier parameter is mods+1. */
static uint32_t csi_mods(const uint8_t *p, uint32_t len)
{
    uint32_t m = 0;
    if (csi_param(p, len, 2, &m) && m >= 1) m -= 1;
    return m & 0xFu;
}

static void csi_dispatch(BrdTtyDecode *d, const uint8_t *p, uint32_t len,
                         uint8_t final, bool ss3)
{
    if (len == 2 && p[0] == '[') {
        /* Linux console: the second '[' is an intermediate byte, and
         * ESC [ [ A .. E are F1 .. F5. */
        switch (final) {
        case 'A': ev_key(d, BRD_TTY_KEY_F1, 0); return;
        case 'B': ev_key(d, BRD_TTY_KEY_F2, 0); return;
        case 'C': ev_key(d, BRD_TTY_KEY_F3, 0); return;
        case 'D': ev_key(d, BRD_TTY_KEY_F4, 0); return;
        case 'E': ev_key(d, BRD_TTY_KEY_F5, 0); return;
        default:  return;
        }
    }
    if ((final == 'M' || final == 'm') && len >= 4 && p[0] == '<') {
        /* SGR 1006: CSI < b ; x ; y M/m — buttons 0-2, motion 32,
         * wheel 64, mods 4/8/16; x/y are 1-based cells. Everything
         * else in the family stays junk and is dropped. */
        uint32_t b = 0, x = 0, y = 0;
        if (csi_param(p + 1, len - 1, 1, &b)
            && csi_param(p + 1, len - 1, 2, &x)
            && csi_param(p + 1, len - 1, 3, &y)
            && b < 256u && x >= 1u && y >= 1u && x <= 32767u
            && y <= 32767u) {
            BrdTtyEvent ev = { .kind = BRD_TTY_EV_MOUSE,
                               .mouse_col = (int16_t)(x - 1),
                               .mouse_row = (int16_t)(y - 1),
                               .mouse_btn = (uint8_t)(b & 3u),
                               .mods = (b >> 2) & 7u };
            if (final == 'm') {
                ev.mouse_act = BRD_TTY_MOUSE_RELEASE;
            } else if (b & 64u) {
                if (ev.mouse_btn == 0) ev.mouse_act = BRD_TTY_MOUSE_WHEEL_UP;
                else if (ev.mouse_btn == 1) ev.mouse_act = BRD_TTY_MOUSE_WHEEL_DOWN;
                else return;
            } else if (b & 32u) {
                if (ev.mouse_btn == 3) return;
                ev.mouse_act = BRD_TTY_MOUSE_DRAG;
            } else {
                if (ev.mouse_btn == 3) return;
                ev.mouse_act = BRD_TTY_MOUSE_PRESS;
            }
            ev_push(d, &ev);
        }
        return;
    }
    uint32_t mods = csi_mods(p, len);
    switch (final) {
    case 'A': ev_key(d, BRD_TTY_KEY_UP, mods); return;
    case 'B': ev_key(d, BRD_TTY_KEY_DOWN, mods); return;
    case 'C': ev_key(d, BRD_TTY_KEY_RIGHT, mods); return;
    case 'D': ev_key(d, BRD_TTY_KEY_LEFT, mods); return;
    case 'H': ev_key(d, BRD_TTY_KEY_HOME, mods); return;
    case 'F': ev_key(d, BRD_TTY_KEY_END, mods); return;
    case 'Z': ev_key(d, BRD_TTY_KEY_TAB, mods | BRD_TTY_MOD_SHIFT); return;
    case 'P': ev_key(d, BRD_TTY_KEY_F1, mods); return;
    case 'Q': ev_key(d, BRD_TTY_KEY_F2, mods); return;
    case 'R':
        /* SS3 R is F3; CSI row;col R is a cursor-position report. */
        if (ss3) ev_key(d, BRD_TTY_KEY_F3, mods);
        return;
    case 'S': ev_key(d, BRD_TTY_KEY_F4, mods); return;

    case 'u': {
        /* kitty: CSI codepoint[:alts];mods[:event][:text] u */
        uint32_t cp = 0;
        if (!csi_param(p, len, 1, &cp)) return;
        switch (cp) {
        case 9:   ev_key(d, BRD_TTY_KEY_TAB, mods); return;
        case 13:  ev_key(d, BRD_TTY_KEY_ENTER, mods); return;
        case 27:  ev_key(d, BRD_TTY_KEY_ESC, mods); return;
        case 127: ev_key(d, BRD_TTY_KEY_BACKSPACE, mods); return;
        default:  ev_text_cp(d, cp, mods); return;
        }
    }

    case 't': {
        uint32_t kind = 0, rows = 0, cols = 0;
        if (csi_param(p, len, 1, &kind) && kind == 8
            && csi_param(p, len, 2, &rows) && csi_param(p, len, 3, &cols)
            && rows > 0 && cols > 0 && rows <= 0x7FFFFFFFu
            && cols <= 0x7FFFFFFFu) {
            BrdTtyEvent ev = { .kind = BRD_TTY_EV_RESIZE,
                               .rows = (int32_t)rows,
                               .cols = (int32_t)cols };
            ev_push(d, &ev);
        }
        return;
    }

    case '~': {
        uint32_t n = 0;
        if (!csi_param(p, len, 1, &n)) return;
        if (d->paste_bracketed && n == 200 && !mods) {
            d->in_paste = true;
            d->paste_hold_len = 0;
            d->paste_aborted = false;
            BrdTtyEvent ev = { .kind = BRD_TTY_EV_PASTE_BEGIN };
            ev_push(d, &ev);
            return;
        }
        if (d->paste_bracketed && n == 201 && !mods) {
            if (d->in_paste) {
                d->in_paste = false;
                d->paste_hold_len = 0;
                BrdTtyEvent ev = { .kind = BRD_TTY_EV_PASTE_END };
                ev_push(d, &ev);
            } else if (d->paste_aborted) {
                d->paste_aborted = false;
                BrdTtyEvent ev = { .kind = BRD_TTY_EV_PASTE_STRAY };
                ev_push(d, &ev);
            }
            return;
        }
        if (n == 27) {
            /* xterm modifyOtherKeys: CSI 27;mods;char ~ */
            uint32_t cp = 0;
            if (csi_param(p, len, 3, &cp) && cp > 0 && cp <= 0x10FFFF) {
                if (cp == 13)      ev_key(d, BRD_TTY_KEY_ENTER, mods);
                else if (cp == 9)  ev_key(d, BRD_TTY_KEY_TAB, mods);
                else if (cp == 27) ev_key(d, BRD_TTY_KEY_ESC, mods);
                else if (cp == 127)
                    ev_key(d, BRD_TTY_KEY_BACKSPACE, mods);
                else               ev_text_cp(d, cp, mods);
            }
            return;
        }
        switch (n) {
        case 1: case 7:  ev_key(d, BRD_TTY_KEY_HOME, mods); return;
        case 2:          ev_key(d, BRD_TTY_KEY_INSERT, mods); return;
        case 3:          ev_key(d, BRD_TTY_KEY_DELETE, mods); return;
        case 4: case 8:  ev_key(d, BRD_TTY_KEY_END, mods); return;
        case 5:          ev_key(d, BRD_TTY_KEY_PAGE_UP, mods); return;
        case 6:          ev_key(d, BRD_TTY_KEY_PAGE_DOWN, mods); return;
        case 11:         ev_key(d, BRD_TTY_KEY_F1, mods); return;
        case 12:         ev_key(d, BRD_TTY_KEY_F2, mods); return;
        case 13:         ev_key(d, BRD_TTY_KEY_F3, mods); return;
        case 14:         ev_key(d, BRD_TTY_KEY_F4, mods); return;
        case 15:         ev_key(d, BRD_TTY_KEY_F5, mods); return;
        case 17:         ev_key(d, BRD_TTY_KEY_F6, mods); return;
        case 18:         ev_key(d, BRD_TTY_KEY_F7, mods); return;
        case 19:         ev_key(d, BRD_TTY_KEY_F8, mods); return;
        case 20:         ev_key(d, BRD_TTY_KEY_F9, mods); return;
        case 21:         ev_key(d, BRD_TTY_KEY_F10, mods); return;
        case 23:         ev_key(d, BRD_TTY_KEY_F11, mods); return;
        case 24:         ev_key(d, BRD_TTY_KEY_F12, mods); return;
        default: return;   /* mouse, bracket reports, junk — ignored */
        }
    }
    case 'M':
        /* X10 mouse report: the bare CSI M carries its button/x/y in the
         * three bytes that follow */
        if (len == 1) d->x10_left = 3;
        return;
    default:
        return;   /* cursor reports, private modes, mouse — not input */
    }
}

/* ── sequence assembly ──────────────────────────────────────────────── */

static void seq_reset(BrdTtyDecode *d)
{
    d->seq_len = 0;
    d->seq_esc = false;
    d->seq_csi = false;
    d->seq_ss3 = false;
    d->seq_osc = false;
    d->seq_utf8 = false;
    d->esc_osc_pending = false;
    d->ctrl_deadline_us = 0;
}

static void ctrl_deadline_set(BrdTtyDecode *d, uint64_t now_us)
{
    d->ctrl_deadline_us = now_us ? now_us + TTY_DECODE_CTRL_TIMEOUT_US : 0;
}

void tty_decode_idle(BrdTtyDecode *d, uint64_t now_us)
{
    if (!d || !now_us || !d->ctrl_deadline_us) return;
    if (now_us < d->ctrl_deadline_us) return;
    d->ctrl_deadline_us = 0;
    if (d->esc_osc_pending) {
        d->esc_osc_pending = false;
        ev_text_cp(d, ']', BRD_TTY_MOD_ALT);
    }
    if (d->seq_osc) {
        d->osc_len = 0;
        seq_reset(d);
    }
    if (d->osc_skip) {
        d->osc_skip = false;
        d->osc_skip_esc = false;
    }
    if (d->str_skip) {
        d->str_skip = false;
        d->str_skip_esc = false;
    }
}

/* Drop every partial sequence and paste/OSC collection: input in flight
 * when the process is stopped must not leak into the resumed session. */
void tty_decode_reset_input(BrdTtyDecode *d)
{
    seq_reset(d);
    d->ctrl_deadline_us = 0;
    d->osc_len = 0;
    d->osc_skip = false;
    d->osc_skip_esc = false;
    d->csi_drop = false;
    d->str_skip = false;
    d->str_skip_esc = false;
    d->prev_cr = false;
    d->x10_left = 0;
    d->paste_hold_len = 0;
    d->in_paste = false;
    d->paste_aborted = false;
    d->utf8_hold_len = 0;
    for (uint32_t i = 0; i < d->ev_count; i++) {
        BrdTtyEvent *ev = &d->ev[(d->ev_head + i) % d->ev_cap];
        if (ev->owned) free((void *)ev->bytes);
    }
    d->ev_head = 0;
    d->ev_count = 0;
}

static bool seq_complete(const BrdTtyDecode *d)
{
    if (d->seq_ss3) return d->seq_len == 3;   /* ESC O <final> */
    if (d->seq_csi) {
        /* Linux console F1-F5: ESC [ [ A .. E — keep reading past "ESC[[" */
        if (d->seq_len == 3 && d->seq[2] == '[') return false;
        return d->seq_len >= 2
            && d->seq[d->seq_len - 1] >= 0x40
            && d->seq[d->seq_len - 1] <= 0x7E;
    }
    return false;
}

static void seq_dispatch(BrdTtyDecode *d)
{
    if (d->seq_csi)
        csi_dispatch(d, d->seq + 2, d->seq_len - 2, d->seq[d->seq_len - 1],
                     false);
    else if (d->seq_ss3)
        csi_dispatch(d, NULL, 0, d->seq[2], true);
    seq_reset(d);
}

/* OSC 52 response: ESC ] 52 ; sel ; payload ST|BEL. The whole run rides
 * up as one owning event; tty_clip_osc52_decode parses it. The buffer
 * grows with the response (clipboards exceed any fixed size). */
static bool osc_byte(BrdTtyDecode *d, uint8_t c)
{
    if (d->osc_len >= d->osc_cap) {
        uint32_t cap = d->osc_cap ? d->osc_cap * 2 : 256;
        if (cap > BRD_TTY_OSC_MAX) return false;
        uint8_t *p = (uint8_t *)realloc(d->osc_buf, cap);
        if (!p) return false;
        d->osc_buf = p;
        d->osc_cap = cap;
    }
    if (d->osc_len >= BRD_TTY_OSC_MAX) return false;
    d->osc_buf[d->osc_len++] = c;
    return true;
}

static void osc_emit(BrdTtyDecode *d)
{
    /* ESC ] 5 2 ; ... → hand the whole run up; everything else drops. */
    if (d->osc_len >= 8 && d->osc_buf[0] == 0x1B && d->osc_buf[1] == ']'
        && d->osc_buf[2] == '5' && d->osc_buf[3] == '2'
        && d->osc_buf[4] == ';') {
        BrdTtyEvent ev = { .kind = BRD_TTY_EV_OSC52, .owned = true,
                           .bytes = d->osc_buf, .len = d->osc_len };
        ev_push(d, &ev);
        d->osc_buf = NULL;      /* the event owns it now */
        d->osc_len = 0;
        d->osc_cap = 0;
        return;
    }
    d->osc_len = 0;             /* reused on the next OSC */
}

/* ── bracketed paste ────────────────────────────────────────────────── */

/* Step the held closer prefix against data[*i]. Returns true when the
 * whole closer matched (the paste ended). */
static bool paste_hold_step(BrdTtyDecode *d, const uint8_t *data,
                            uint32_t *i)
{
    if (data[*i] == (uint8_t)PASTE_END_SEQ[d->paste_hold_len]) {
        d->paste_hold[d->paste_hold_len++] = data[*i];
        (*i)++;
        if (d->paste_hold_len == 6) {
            d->paste_hold_len = 0;
            d->in_paste = false;
            BrdTtyEvent ev = { .kind = BRD_TTY_EV_PASTE_END };
            ev_push(d, &ev);
            return true;
        }
        return false;
    }
    /* the held bytes were ordinary content */
    ev_paste_slice(d, d->paste_hold, d->paste_hold_len);
    d->paste_hold_len = 0;
    return false;
}

static void paste_feed(BrdTtyDecode *d, const uint8_t *data, uint32_t len,
                       uint32_t *i)
{
    /* complete a closer prefix held from the previous feed */
    while (d->paste_hold_len > 0 && *i < len && d->in_paste)
        if (paste_hold_step(d, data, i)) return;
    if (!d->in_paste) return;

    uint32_t start = *i;
    while (*i < len) {
        if (data[*i] == 0x1B) {
            uint32_t n = len - *i;
            if (n >= 6 && memcmp(data + *i, PASTE_END_SEQ, 6) == 0) {
                if (*i > start)
                    ev_paste_slice(d, data + start, *i - start);
                *i += 6;
                d->in_paste = false;
                d->paste_hold_len = 0;
                BrdTtyEvent ev = { .kind = BRD_TTY_EV_PASTE_END };
                ev_push(d, &ev);
                return;
            }
            if (n < 6 && memcmp(data + *i, PASTE_END_SEQ, n) == 0) {
                /* possible closer split across feeds: hold it */
                if (*i > start)
                    ev_paste_slice(d, data + start, *i - start);
                memcpy(d->paste_hold, data + *i, n);
                d->paste_hold_len = n;
                *i = len;
                return;
            }
        }
        (*i)++;
    }

    if (len > start)
        ev_paste_slice(d, data + start, len - start);
}

/* ── feed ───────────────────────────────────────────────────────────── */

static void c1_start(BrdTtyDecode *d, uint8_t c, uint64_t now_us)
{
    switch (c) {
    case 0x9B:   /* CSI */
        seq_reset(d);
        d->seq[0] = 0x1B;
        d->seq[1] = '[';
        d->seq_len = 2;
        d->seq_csi = true;
        break;
    case 0x9D:   /* OSC */
        seq_reset(d);
        d->seq[0] = 0x1B;
        d->seq[1] = ']';
        d->seq_len = 2;
        d->seq_osc = true;
        d->osc_len = 0;
        ctrl_deadline_set(d, now_us);
        (void)osc_byte(d, 0x1B);
        (void)osc_byte(d, ']');
        break;
    case 0x90:   /* DCS */
    case 0x98:   /* SOS */
    case 0x9E:   /* PM */
    case 0x9F:   /* APC */
        seq_reset(d);
        d->str_skip = true;
        d->str_skip_esc = false;
        ctrl_deadline_set(d, now_us);
        break;
    default:     /* other C1 controls are swallowed */
        break;
    }
}

void tty_decode_feed(BrdTtyDecode *d, const uint8_t *data, uint32_t len)
{
    tty_decode_feed_at(d, data, len, 0);
}

void tty_decode_feed_at(BrdTtyDecode *d, const uint8_t *data, uint32_t len,
                        uint64_t now_us)
{
    uint32_t i = 0;
    if (now_us) tty_decode_idle(d, now_us);

    /* 0. a UTF-8 sequence split by the previous feed read */
    if (d->utf8_hold_len) {
        uint8_t lead = d->utf8_hold[0];
        uint32_t want = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
        while (d->utf8_hold_len < want && i < len
               && (data[i] & 0xC0) == 0x80)
            d->utf8_hold[d->utf8_hold_len++] = data[i++];
        if (d->utf8_hold_len < want && i >= len) return;   /* still split */
        if (d->utf8_hold_len == 2 && lead == 0xC2
            && d->utf8_hold[1] >= 0x80 && d->utf8_hold[1] <= 0x9F) {
            c1_start(d, d->utf8_hold[1], now_us);
        } else {
            /* complete, or the next byte is not a continuation: a broken
             * lead is handed up as text rather than swallowed */
            ev_text_inline(d, d->utf8_hold, d->utf8_hold_len, 0);
        }
        d->utf8_hold_len = 0;
    }

    while (i < len) {
        uint8_t c = data[i];
        bool had_cr = d->prev_cr;
        d->prev_cr = false;

        if (d->esc_osc_pending) {
            if ((c >= '0' && c <= '9') || c == '?') {
                d->esc_osc_pending = false;
                d->seq_osc = true;
                d->seq[0] = 0x1B;
                d->seq[1] = ']';
                d->seq_len = 2;
                d->osc_len = 0;
                (void)osc_byte(d, 0x1B);
                (void)osc_byte(d, ']');
                continue;
            }
            d->esc_osc_pending = false;
            d->ctrl_deadline_us = 0;
            ev_text_cp(d, ']', BRD_TTY_MOD_ALT);
            continue;
        }

        /* 0a. an oversized OSC payload is dropped through its terminator;
         * its base64 tail must never reach the document as text */
        if (d->osc_skip) {
            if (c == 0x07 || c == 0x9C
                || (d->osc_skip_esc && c == '\\')) {
                d->osc_skip = false;
                d->osc_skip_esc = false;
                d->ctrl_deadline_us = 0;
            } else {
                d->osc_skip_esc = c == 0x1B;
            }
            i++;
            continue;
        }

        /* 0aa. DCS/APC/PM/SOS payload: drop through ST */
        if (d->str_skip) {
            if (c == 0x9C || (d->str_skip_esc && c == '\\')) {
                d->str_skip = false;
                d->str_skip_esc = false;
                d->ctrl_deadline_us = 0;
            } else {
                d->str_skip_esc = c == 0x1B;
            }
            i++;
            continue;
        }

        /* 0b. the payload of an X10 mouse report */
        if (d->x10_left) {
            d->x10_left--;
            i++;
            continue;
        }

        /* 0c. an oversized CSI run: swallow through its final byte */
        if (d->csi_drop) {
            if (c >= 0x40u && c <= 0x7Eu) d->csi_drop = false;
            i++;
            continue;
        }

        /* 1. sequence assembly (held from a previous feed) */
        if (d->seq_len > 0) {
            if (d->seq_esc) {
                if (c == 0x1B) {
                    /* ESC ESC is two presses, not an Alt prefix: deliver
                     * the first and keep the second as a lone ESC */
                    ev_key(d, BRD_TTY_KEY_ESC, 0);
                    i++;
                    continue;
                }
                d->seq[1] = c;
                d->seq_len = 2;
                d->seq_esc = false;
                if (c >= 0x80) {
                    /* Alt with a non-ASCII layout letter (e.g. Alt+Z on a
                     * Russian layout): hold the UTF-8 sequence */
                    if (c < 0xC0) {
                        seq_reset(d);
                        i++;
                        continue;
                    }
                    d->seq[1] = c;
                    d->seq_len = 2;
                    d->seq_esc = false;
                    d->seq_utf8 = true;
                    i++;
                    continue;
                }
                if (c == '[') {
                    d->seq_csi = true;
                } else if (c == 'O') {
                    d->seq_ss3 = true;
                } else if (c == ']') {
                    seq_reset(d);
                    d->esc_osc_pending = true;
                    ctrl_deadline_set(d, now_us);
                } else if (c == 'P' || c == 'X' || c == '^' || c == '_') {
                    seq_reset(d);
                    d->str_skip = true;
                    d->str_skip_esc = false;
                    ctrl_deadline_set(d, now_us);
                } else if (c == '\\') {
                    seq_reset(d);
                } else {
                    ev_text_cp(d, c, BRD_TTY_MOD_ALT);
                    seq_reset(d);
                }
                i++;
                continue;
            }
            if (d->seq_osc) {
                if (c == 0x9C) {
                    (void)osc_byte(d, 0x1B);
                    (void)osc_byte(d, '\\');
                    osc_emit(d);
                    seq_reset(d);
                    i++;
                    continue;
                }
                if (!osc_byte(d, c)) {
                    /* oversized or OOM: drop the rest of the run, up to
                     * its BEL/ST terminator */
                    bool term = c == 0x07 || c == 0x9C
                             || (c == '\\' && d->osc_len >= 1
                                 && d->osc_buf[d->osc_len - 1] == 0x1B);
                    d->osc_len = 0;
                    d->seq_osc = false;
                    d->seq_len = 0;
                    if (!term) {
                        d->osc_skip = true;
                        d->osc_skip_esc = c == 0x1B;
                        ctrl_deadline_set(d, now_us);
                    } else {
                        d->ctrl_deadline_us = 0;
                    }
                } else if (c == 0x07
                           || (c == '\\'
                               && d->osc_len >= 2
                               && d->osc_buf[d->osc_len - 2] == 0x1B)) {
                    osc_emit(d);
                    seq_reset(d);
                }
                i++;
                continue;
            }
            if (d->seq_utf8) {
                uint8_t lead = d->seq[1];
                uint32_t want = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
                if ((c & 0xC0) != 0x80) {
                    seq_reset(d);
                    i++;
                    continue;
                }
                d->seq[d->seq_len++] = c;
                if (d->seq_len == 1 + want) {
                    ev_text_inline(d, d->seq + 1, want, BRD_TTY_MOD_ALT);
                    seq_reset(d);
                }
                i++;
                continue;
            }
            if (d->seq_len < (uint32_t)sizeof d->seq) {
                d->seq[d->seq_len++] = c;
                if (seq_complete(d)) seq_dispatch(d);
                i++;
                continue;
            }
            if (d->seq_csi && c >= 0x40u && c <= 0x7Eu) {
                seq_reset(d);   /* oversized CSI ends on this byte */
                i++;
                continue;
            }
            if (d->seq_csi) d->csi_drop = true;
            seq_reset(d);
            i++;
            continue;
        }

        /* 2. bracketed paste: raw pass-through with the closer scanned */
        if (d->in_paste) {
            paste_feed(d, data, len, &i);
            continue;
        }

        /* 3. ESC */
        if (c == 0x1B) {
            d->seq[0] = c;
            d->seq_len = 1;
            d->seq_esc = true;
            i++;
            continue;
        }

        /* 4. C0 */
        if (c == '\t') { ev_key(d, BRD_TTY_KEY_TAB, 0); i++; continue; }
        if (c == '\r' || c == '\n') {
            if (c == '\n' && had_cr) {
                i++;
                continue;
            }
            ev_key(d, BRD_TTY_KEY_ENTER, 0);
            if (c == '\r') d->prev_cr = true;
            i++;
            continue;
        }
        if (c == 0x7F) {
            ev_key(d, BRD_TTY_KEY_BACKSPACE, 0);
            i++;
            continue;
        }
        if (c == 0x08) {
            ev_key(d, BRD_TTY_KEY_BACKSPACE, BRD_TTY_MOD_CTRL);
            i++;
            continue;
        }
        if (c < 0x20) {
            /* C0 control letter → ctrl+letter normalization */
            static const char tail[4] = { '\\', ']', '^', '_' };
            uint8_t ch = c == 0x00 ? (uint8_t)' '
                       : c <= 0x1A ? (uint8_t)('a' + (c - 1))
                                   : (uint8_t)tail[c - 0x1C];
            ev_text_cp(d, ch, BRD_TTY_MOD_CTRL);
            i++;
            continue;
        }

        /* 5. printable ASCII run → one borrowed TEXT event */
        if (c < 0x7F) {
            uint32_t n = 1;
            while (i + n < len && data[i + n] >= 0x20 && data[i + n] < 0x7F)
                n++;
            ev_text_slice(d, data + i, n, 0);
            i += n;
            continue;
        }

        /* 5b. C1 controls (raw or their UTF-8 C2 xx form) */
        if (c >= 0x80u && c <= 0x9Fu) {
            c1_start(d, c, now_us);
            i++;
            continue;
        }
        if (c == 0xC2u && i + 1 < len && data[i + 1] >= 0x80u
            && data[i + 1] <= 0x9Fu) {
            c1_start(d, data[i + 1], now_us);
            i += 2;
            continue;
        }

        /* 6. UTF-8 lead: pass the sequence through raw */
        {
            uint32_t want = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
            uint32_t have = len - i;
            uint32_t k = 1;
            while (k < want && k < have && (data[i + k] & 0xC0) == 0x80) k++;
            if (k < want && k == have) {
                /* the sequence continues in the next read */
                memcpy(d->utf8_hold, data + i, k);
                d->utf8_hold_len = k;
                i = len;
                continue;
            }
            ev_text_slice(d, data + i, k, 0);
            i += k;
            continue;
        }
    }
}

void tty_decode_flush(BrdTtyDecode *d)
{
    if (d->seq_len == 1 && d->seq_esc && d->seq[0] == 0x1B) {
        ev_key(d, BRD_TTY_KEY_ESC, 0);
        seq_reset(d);
    }
}

void tty_decode_paste_abort(BrdTtyDecode *d)
{
    if (!d->in_paste) return;
    if (d->paste_hold_len) {
        ev_paste_slice(d, d->paste_hold, d->paste_hold_len);
        d->paste_hold_len = 0;
    }
    d->in_paste = false;
    d->paste_aborted = true;
    BrdTtyEvent ev = { .kind = BRD_TTY_EV_PASTE_END };
    ev_push(d, &ev);
}

bool tty_decode_pop(BrdTtyDecode *d, BrdTtyEvent *out)
{
    if (d->ev_count == 0) return false;
    *out = d->ev[d->ev_head];
    d->ev_head = (d->ev_head + 1) % d->ev_cap;
    d->ev_count--;
    return true;
}
