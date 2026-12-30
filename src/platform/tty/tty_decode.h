#pragma once
#include <stdint.h>
#include <stdbool.h>

/*
 * tty_decode.h — terminal input decoder: bytes → events, a pure state
 * machine with no I/O. Understands the xterm legacy sequences (CSI /
 * SS3, tilde keys, alt-prefix ESC, C0 control chars), the kitty CSI u
 * form, xterm modifyOtherKeys, xterm window-op resize reports, OSC 52
 * clipboard responses and bracketed paste. Except EV_OSC52, events
 * reference the caller's feed buffer (or decoder-internal byte arrays)
 * and are valid until the next tty_decode_feed; pop everything before
 * the next feed.
 */

typedef enum {
    BRD_TTY_KEY_NONE = 0,
    BRD_TTY_KEY_UP, BRD_TTY_KEY_DOWN, BRD_TTY_KEY_LEFT, BRD_TTY_KEY_RIGHT,
    BRD_TTY_KEY_HOME, BRD_TTY_KEY_END,
    BRD_TTY_KEY_PAGE_UP, BRD_TTY_KEY_PAGE_DOWN,
    BRD_TTY_KEY_INSERT, BRD_TTY_KEY_DELETE,
    BRD_TTY_KEY_ENTER, BRD_TTY_KEY_TAB, BRD_TTY_KEY_BACKSPACE,
    BRD_TTY_KEY_ESC,
    BRD_TTY_KEY_F1, BRD_TTY_KEY_F2, BRD_TTY_KEY_F3, BRD_TTY_KEY_F4,
    BRD_TTY_KEY_F5, BRD_TTY_KEY_F6, BRD_TTY_KEY_F7, BRD_TTY_KEY_F8,
    BRD_TTY_KEY_F9, BRD_TTY_KEY_F10, BRD_TTY_KEY_F11, BRD_TTY_KEY_F12
} BrdTtyKey;

/* xterm modifier encoding: the CSI parameter carries mods+1. */
#define BRD_TTY_MOD_SHIFT 1u
#define BRD_TTY_MOD_ALT   2u
#define BRD_TTY_MOD_CTRL  4u
#define BRD_TTY_MOD_META  8u

typedef enum {
    BRD_TTY_EV_NONE = 0,
    /* Typed text: a borrowed slice (bytes/len) or the inline utf8 form
     * produced by CSI u / modifyOtherKeys (utf8_len > 0). */
    BRD_TTY_EV_TEXT,
    BRD_TTY_EV_KEY,
    BRD_TTY_EV_PASTE_BEGIN, BRD_TTY_EV_PASTE, BRD_TTY_EV_PASTE_END,
    BRD_TTY_EV_RESIZE,
    /* The whole ESC]52;...ST/BEL run; bytes are malloc'd — owned by the
     * event, the consumer frees them (clipboards exceed any fixed
     * buffer, so this is the one owning event). */
    BRD_TTY_EV_OSC52,
    BRD_TTY_EV_PASTE_STRAY,
    BRD_TTY_EV_MOUSE
} BrdTtyEvKind;

/* EV_MOUSE actions (SGR 1006 encoding). */
typedef enum {
    BRD_TTY_MOUSE_NONE = 0,
    BRD_TTY_MOUSE_PRESS,
    BRD_TTY_MOUSE_RELEASE,
    BRD_TTY_MOUSE_DRAG,
    BRD_TTY_MOUSE_WHEEL_UP,
    BRD_TTY_MOUSE_WHEEL_DOWN
} BrdTtyMouse;

typedef struct {
    BrdTtyEvKind   kind;
    bool           owned;  /* EV_OSC52: consumer frees bytes */
    BrdTtyKey      key;    /* EV_KEY */
    uint32_t       mods;   /* BRD_TTY_MOD_* bitset */
    uint8_t        utf8[4]; uint32_t utf8_len;  /* EV_TEXT inline form */
    const uint8_t *bytes;  uint32_t len;       /* EV_TEXT slice / PASTE /
                                                * EV_OSC52 */
    int32_t        rows, cols;                  /* EV_RESIZE */
    int16_t        mouse_row, mouse_col;        /* EV_MOUSE, 0-based */
    uint8_t        mouse_btn, mouse_act;        /* buttons 0-2; BrdTtyMouse */
} BrdTtyEvent;

/* Event queue growth: dense C0/ENTER input emits one event per byte, so a
 * fixed 512-slot queue lost input. The queue starts small and doubles;
 * the cap only guards an external caller feeding a huge dense buffer
 * without draining (the app feeds at most one 4 KiB read). */
#define BRD_TTY_DEC_EVENT_INIT 512
#define BRD_TTY_DEC_EVENT_MAX  (1u << 20)

typedef struct {
    bool         paste_bracketed;   /* the app wrote CSI ?2004h */
    bool         paste_aborted;
    /* sequence assembly */
    uint8_t      seq[64];
    uint32_t     seq_len;
    bool         seq_esc, seq_csi, seq_ss3, seq_osc, seq_utf8;
    bool         esc_osc_pending;   /* ESC ] awaits a digit or '?' */
    uint64_t     ctrl_deadline_us;  /* unterminated OSC/DCS deadline */
    /* OSC 52 collection (malloc'd, grows as the response arrives) */
    uint8_t     *osc_buf;
    uint32_t     osc_len, osc_cap;
    /* an oversized OSC run: swallow through BEL/ST instead of reparsing
     * the payload as typed input */
    bool         osc_skip, osc_skip_esc;
    /* an oversized CSI run: swallow through its final byte */
    bool         csi_drop;
    /* DCS/APC/PM/SOS payload: swallow through ST */
    bool         str_skip, str_skip_esc;
    /* suppress the LF of a CRLF pair */
    bool         prev_cr;
    /* the payload bytes still to drop after an X10 mouse report (CSI M) */
    uint8_t      x10_left;
    /* bracketed paste: a held terminator prefix copied out of the feed
     * (the 201~ closer may split across feeds) */
    uint8_t      paste_hold[6];
    uint32_t     paste_hold_len;
    bool         in_paste;
    /* a UTF-8 sequence cut by a read boundary: the lead and the
     * continuations seen so far, joined with the next feed */
    uint8_t      utf8_hold[4];
    uint32_t     utf8_hold_len;
    /* event queue */
    BrdTtyEvent *ev;
    uint32_t     ev_cap, ev_head, ev_count;
} BrdTtyDecode;

void tty_decode_init(BrdTtyDecode *dec);
void tty_decode_close(BrdTtyDecode *dec);
#define TTY_DECODE_CTRL_TIMEOUT_US 300000ull

/* Feed raw bytes; queued events pop through tty_decode_pop. now_us is the
 * monotonic clock used for unterminated control sequence deadlines. */
void tty_decode_feed(BrdTtyDecode *dec, const uint8_t *data, uint32_t len);
void tty_decode_feed_at(BrdTtyDecode *dec, const uint8_t *data, uint32_t len,
                        uint64_t now_us);
/* A bare ESC held for the next read resolves into an ESC key press. */
void tty_decode_flush(BrdTtyDecode *dec);
/* Expire unterminated OSC/DCS/string states after their total lifetime. */
void tty_decode_idle(BrdTtyDecode *dec, uint64_t now_us);
/* Abort a bracketed paste: flush the held closer prefix as content and
 * close the paste; a later stray 201~ is reported separately. */
void tty_decode_paste_abort(BrdTtyDecode *dec);
/* Drop partial sequences, paste state and OSC collection (suspend). */
void tty_decode_reset_input(BrdTtyDecode *dec);
bool tty_decode_pop(BrdTtyDecode *dec, BrdTtyEvent *out);
