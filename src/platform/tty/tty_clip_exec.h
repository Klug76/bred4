#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/*
 * tty_clip_exec.h — the exec fallback of the clipboard layer: when the
 * terminal does not answer OSC 52 queries, the paste reads the system
 * clipboard through a child tool (pbpaste on macOS, xclip/xsel on
 * Linux). Fixed argv only — no user data reaches the command line;
 * helpers are resolved from fixed absolute candidates and executed with
 * a minimal environment, no shell is involved.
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

/* Same, reporting the helper name that accepted the payload. */
bool tty_clip_exec_write_info(const uint8_t *bytes, size_t len,
                              char *tool, size_t tool_cap);

/* Store in the tmux buffer when $TMUX is set. out_legacy=true when the
 * old `load-buffer -` fallback was used (outer clipboard not updated). */
bool tty_clip_exec_tmux_write(const uint8_t *bytes, size_t len,
                              bool *out_legacy);
void tty_clip_exec_set_tmux_backend(
    bool (*write)(const uint8_t *bytes, size_t len, bool *out_legacy));

/* Forget the cached tool probe; the next exec call probes again. */
void tty_clip_exec_debug_reset_probe(void);

/* Test seams: replace helper candidates with <dir>/<name>, and override
 * the 16 MiB clipboard payload/read cap (0 restores production values). */
void tty_clip_exec_debug_set_helper_dir(const char *dir);
void tty_clip_exec_debug_set_max_bytes(size_t max);
