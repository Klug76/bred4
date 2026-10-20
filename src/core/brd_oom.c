#include "brd_oom.h"

static BrdOomFn g_hook;

void brd_oom_set_hook(BrdOomFn fn) { g_hook = fn; }

void brd_oom_report(const char *source, const char *site,
                    size_t bytes, const char *detail)
{
    if (g_hook) g_hook(source, site, bytes, detail);
}