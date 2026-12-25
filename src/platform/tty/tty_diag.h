#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* Byte sanitiser for non-TUI diagnostics: C0 (except LF), DEL, raw and
 * UTF-8 C1 controls, and broken UTF-8 become \xNN escapes. */

size_t tty_diag_sanitize(const uint8_t *in, size_t len, uint8_t *out,
                         size_t cap);
void tty_diag_printf(const char *fmt, ...);
void tty_diag_eprintf(const char *fmt, ...);

/* Test seam: NULL restores stdout/stderr. */
void tty_diag_set_streams(FILE *out, FILE *err);
