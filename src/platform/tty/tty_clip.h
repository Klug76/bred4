#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/*
 * tty_clip.h — the clipboard layer of the TTY target: the OSC 52 codec
 * (encode a query or a copy, decode a terminal response) and the
 * in-session store behind the BrdEditEnv.clip_get/clip_set seam.
 *
 * OSC 52 carries text only: the column marker survives inside the
 * session through the store and degrades to a plain stream paste across
 * apps (design_edit_state_core §6 divergence registry). The
 * pbcopy/xclip exec fallback is T3 runtime, not a codec concern.
 */

typedef struct {
    uint8_t *bytes;    /* last copy (in-session), malloc'd; NULL = empty */
    uint32_t len;
    bool     column;
    bool     has;      /* something was stored at least once */
} BrdTtyClipStore;

void tty_clip_store_init(BrdTtyClipStore *c);
void tty_clip_store_close(BrdTtyClipStore *c);

/* BrdEditEnv seams (ud = BrdTtyClipStore*). Contract: get false =
 * nothing to paste (never stored); true with len 0 = an empty clip.
 * set false = the store could not take the bytes (OOM). */
bool tty_clip_get(void *ud, uint8_t **out_bytes, uint32_t *out_len,
                  bool *out_column);
bool tty_clip_set(void *ud, const uint8_t *bytes, uint32_t len,
                  bool column);

/* Build ESC]52;<sel>;<base64>ST (or ESC]52;<sel>;?ST when query):
 * the bytes the app writes to the tty. sel is 'c' (clipboard), 'p'
 * (primary) or 's' (selection). Malloc'd, caller frees. */
uint8_t *tty_clip_osc52_encode(const uint8_t *text, size_t len, char sel,
                               bool query, size_t *out_len);

typedef enum {
    TTY_CLIP_OSC_OK = 0,
    TTY_CLIP_OSC_EMPTY,
    TTY_CLIP_OSC_REFUSED,
    TTY_CLIP_OSC_INVALID
} TtyClipOscStatus;

/* Parse one OSC 52 response (the whole ESC]52;sel;<b64>ST|BEL run the
 * decoder handed up). Empty payloads are EMPTY; '?' refusals are REFUSED.
 * Out is malloc'd on OK, caller frees. */
TtyClipOscStatus tty_clip_osc52_decode(const uint8_t *seq, size_t len,
                                       uint8_t **out, size_t *out_len,
                                       char *out_sel);

#define TTY_CLIP_OSC52_MAX_BYTES (256u * 1024u)
#define TTY_CLIP_MAX_BYTES (16u * 1024u * 1024u)
bool tty_clip_osc52_publish_ok(size_t len);
void tty_clip_debug_set_osc52_max(size_t max);
