#pragma once
#include <stdint.h>
#include <stdbool.h>

/*
 * tty_term.h — the terminal I/O seam. T3's main loop drives everything
 * through these pointers; tests plug a fake ops struct and never touch a
 * real terminal. The POSIX implementation is a process singleton (a TTY
 * app owns exactly one terminal): raw mode enter/leave, non-blocking
 * reads (raw mode sets VMIN=0/VTIME=0), the window size and a
 * SIGWINCH flag the handler sets (async-signal-safe: only a volatile
 * sig_atomic_t store).
 */

typedef struct {
    void *ud;
    bool (*raw_enter)(void *ud);   /* cfmakeraw + VMIN=0/VTIME=0 */
    void (*raw_leave)(void *ud);   /* restore the saved termios */
    /* >0 = bytes read, 0 = nothing available (never blocks). */
    int  (*read_bytes)(void *ud, uint8_t *buf, int cap);
    bool (*get_size)(void *ud, int32_t *rows, int32_t *cols);
    /* Consume the pending SIGWINCH flag: true = a resize happened. */
    bool (*winch_pop)(void *ud);
    /* T3.1: emit painted bytes (false = fatal write error), block until
     * input may be available or the timeout passes (1 = maybe input,
     * 0 = timed out, -1 = EOF/error), and a monotonic microsecond
     * clock (the `now_us` seam of the core). */
    bool (*write_out)(void *ud, const uint8_t *bytes, int len);
    int  (*wait_ms)(void *ud, int timeout_ms);
    uint64_t (*now_us)(void *ud);
} BrdTtyOps;

/* The POSIX implementation (stdin/stdout of the process). */
const BrdTtyOps *tty_term_ops(void);
