#include "brd_alloc.h"
#include <stdlib.h>

static unsigned g_skip;
static int      g_armed;

/* True exactly once: after `g_skip` successful calls the next call fails
 * and the hook disarms. */
static int should_fail(void)
{
    if (!g_armed) return 0;
    if (g_skip) { g_skip--; return 0; }
    g_armed = 0;
    return 1;
}

void *brd_malloc(size_t size)
{
    if (should_fail()) return NULL;
    return malloc(size);
}

void *brd_calloc(size_t count, size_t size)
{
    if (should_fail()) return NULL;
    return calloc(count, size);
}

void *brd_realloc(void *ptr, size_t size)
{
    if (should_fail()) return NULL;
    return realloc(ptr, size);
}

void brd_alloc_fail_at(unsigned ordinal)
{
    g_skip  = ordinal ? ordinal - 1 : 0;
    g_armed = ordinal != 0;
}
