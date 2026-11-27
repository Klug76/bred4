#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/brd_file_error.h"

/* POSIX errno -> portable kind for the tty file owners. The direction
 * only disambiguates EIO (read vs write failure); unknown codes stay
 * OTHER so the caller can fall back to "system error <N>". */
BrdFileErrorKind tty_file_error_kind(uint32_t err, bool writing);

/* Fixed English reason for the status line, mirroring win_file_io.c and
 * the mac FileErrors.swift table; the core keeps UI text out, so the
 * wording is duplicated per platform until a shared home is agreed. */
const char *tty_file_error_text(BrdFileErrorKind kind);
