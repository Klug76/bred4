#pragma once
#include <windows.h>
#include <stdbool.h>
#include <stdint.h>

/*
 * win_update_verify.h — updater verification primitives shared by the
 * unelevated process and the elevated update child: manifest signature,
 * SHA-256 and the PE shape. VERSIONINFO lives in win_file_io.
 */

bool win_update_verify_manifest(const uint8_t *data, size_t len,
                                const uint8_t *sig, size_t sig_len);
bool win_update_sha256(const uint8_t *data, size_t len, uint8_t out[32]);
bool win_update_pe_is_x64(const uint8_t *data, size_t len);
