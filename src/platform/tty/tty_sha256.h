#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/*
 * tty_sha256.h — the local SHA-256 implementation of the TTY layer (the
 * elevated-save protocol and its verification). No external crypto
 * dependency; contexts and buffers holding document bytes are wiped with
 * tty_secure_zero before release.
 */

typedef struct {
    uint32_t h[8];
    uint64_t total;
    uint8_t  buf[64];
    size_t   fill;
} TtySha256;

void tty_sha256_init(TtySha256 *s);
void tty_sha256_update(TtySha256 *s, const void *data, size_t len);
void tty_sha256_final(TtySha256 *s, uint8_t out[32]);
void tty_sha256_bytes(const void *data, size_t len, uint8_t out[32]);

/* Hash the whole file through pread from offset 0. The descriptor's
 * offset is not touched. false + *out_errno on read failure. */
bool tty_sha256_fd(int fd, uint8_t out[32], uint32_t *out_errno);

/* Volatile-zero a buffer so the compiler cannot elide the store. */
void tty_secure_zero(void *data, size_t len);
