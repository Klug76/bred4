#ifndef BRED4_TEST_ASSETS_H
#define BRED4_TEST_ASSETS_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "test_asset_paths.h"

static bool g_test_asset_missing;

/* Open an asset and record a process-level skip when it is absent. The
 * caller treats NULL as "test body done" and returns; main converts a
 * successful utest run into exit code 77 for CTest's SKIP_RETURN_CODE. */
static uint8_t *asset_open_or_skip(const char *name, size_t *out_len)
{
    char full[512];
    if (out_len) *out_len = 0;
    if (!asset_find_path(name, full, sizeof full)) {
        g_test_asset_missing = true;
        return NULL;
    }

    FILE *f = fopen(full, "rb");
    if (!f) {
        g_test_asset_missing = true;
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        g_test_asset_missing = true;
        return NULL;
    }
    long sz = ftell(f);
    if (sz <= 0) {
        fclose(f);
        g_test_asset_missing = true;
        return NULL;
    }
    rewind(f);

    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 2);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        g_test_asset_missing = true;
        return NULL;
    }
    fclose(f);
    buf[sz] = 0;
    buf[sz + 1] = 0;
    if (out_len) *out_len = (size_t)sz;
    return buf;
}

static int asset_exit_code(int rc)
{
    return (rc == 0 && g_test_asset_missing) ? 77 : rc;
}

#endif
