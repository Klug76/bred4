#pragma once
#include <stdint.h>
#include "brd_file.h"

/*
 * brd_codepages.h — single-byte codepage tables (windows-1251, IBM866,
 * KOI8-R), generated from the Unicode consortium mappings. Shared by the
 * brd_sesc codec and the encoding detector. 0x00–0x7F are ASCII identity
 * in all three; byte 0x98 of windows-1251 is undefined.
 */

/* byte -> Unicode codepoint; 0 = undefined byte of the codepage. */
uint32_t brd_cp_byte_to_cp(BrdEncoding enc, uint8_t b);

/* Unicode codepoint -> byte; -1 = not representable in the codepage. */
int brd_cp_cp_to_byte(BrdEncoding enc, uint32_t cp);
