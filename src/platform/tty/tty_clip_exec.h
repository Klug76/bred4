#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/*
 * tty_clip_exec.h — the exec fallback of the clipboard layer: when the
 * terminal does not answer OSC 52 queries, the paste reads the system
 * clipboard through a child tool (pbpaste on macOS, xclip/xsel on
 * Linux). Fixed argv only — no user data reaches the command line;
 * the tools are resolved through PATH by execvp, no shell is involved.
 */

/* Backend seam: NULL arguments restore the exec implementation. */
void tty_clip_exec_set_backend(
    bool (*read)(uint8_t **out, size_t *out_len),
    bool (*write)(const uint8_t *bytes, size_t len));

/* The system clipboard contents (malloc'd, caller frees); false when no
 * tool is available or the tool failed. */
bool tty_clip_exec_read(uint8_t **out, size_t *out_len);

/* Push bytes to the system clipboard; false on failure. */
bool tty_clip_exec_write(const uint8_t *bytes, size_t len);

/* Forget the cached tool probe; the next exec call probes again. */
void tty_clip_exec_debug_reset_probe(void);
