#include "brd_oom.h"

#include <stdatomic.h>
#include <string.h>

/* Reports within one command are rare; eight slots cover a failed
 * prepare followed by a failed retry plus unrelated tolerated failures.
 * An unrecovered entry evicted from the ring is not lost: it moves to the
 * carry list, so a report storm of recovered failures cannot hide the one
 * failure the UI must explain. Both lists are bounded (8 + 32 entries per
 * command); beyond that the oldest unrecovered report is dropped. */
#define OOM_RING 8
#define OOM_CARRY 32

typedef struct {
    uint64_t   seq;
    BrdOomKind kind;
    bool       recovered;
} OomEntry;

static _Atomic(BrdOomFn) g_hook;
static _Atomic uint64_t g_seq;
static atomic_flag g_lock = ATOMIC_FLAG_INIT;
static OomEntry g_ring[OOM_RING];
static OomEntry g_carry[OOM_CARRY];   /* evicted unrecovered, oldest first */
static int      g_carry_n;

static void oom_lock(void)
{
    while (atomic_flag_test_and_set_explicit(&g_lock, memory_order_acquire))
        ;
}

static void oom_unlock(void)
{
    atomic_flag_clear_explicit(&g_lock, memory_order_release);
}

static BrdOomKind oom_classify(const char *source)
{
    if (!source) return BRD_OOM_KIND_INTERNAL;
    if (strcmp(source, "flo") == 0
        || strcmp(source, "malloc") == 0
        || strcmp(source, "calloc") == 0
        || strcmp(source, "pressure") == 0)
        return BRD_OOM_KIND_MEMORY;
    if (strcmp(source, "limit") == 0) return BRD_OOM_KIND_DOC_LIMIT;
    if (strcmp(source, "history") == 0) return BRD_OOM_KIND_HISTORY;
    return BRD_OOM_KIND_INTERNAL;
}

void brd_oom_set_hook(BrdOomFn fn)
{
    atomic_store_explicit(&g_hook, fn, memory_order_release);
}

uint64_t brd_oom_mark(void)
{
    return atomic_load_explicit(&g_seq, memory_order_acquire);
}

void brd_oom_report(const char *source, const char *site,
                    size_t bytes, const char *detail)
{
    oom_lock();
    uint64_t seq = atomic_load_explicit(&g_seq, memory_order_relaxed) + 1;
    atomic_store_explicit(&g_seq, seq, memory_order_release);
    OomEntry *e = &g_ring[seq % OOM_RING];
    if (e->seq && !e->recovered && e->kind != BRD_OOM_KIND_INTERNAL) {
        /* Keep the failure the ring is about to evict: queries ask for the
         * earliest unrecovered report, not for the newest one. */
        if (g_carry_n == OOM_CARRY) {
            memmove(g_carry, g_carry + 1,
                    (OOM_CARRY - 1) * sizeof g_carry[0]);
            g_carry_n--;
        }
        g_carry[g_carry_n++] = *e;
    }
    e->seq       = seq;
    e->kind      = oom_classify(source);
    e->recovered = false;
    oom_unlock();

    const BrdOomFn hook =
        atomic_load_explicit(&g_hook, memory_order_acquire);
    if (hook) hook(source, site, bytes, detail);
}

void brd_oom_recover_since(uint64_t mark)
{
    oom_lock();
    for (int i = 0; i < OOM_RING; i++)
        if (g_ring[i].seq > mark) g_ring[i].recovered = true;
    int keep = 0;
    for (int i = 0; i < g_carry_n; i++) {
        if (g_carry[i].seq > mark) continue;   /* recovered: drop */
        g_carry[keep++] = g_carry[i];
    }
    g_carry_n = keep;
    oom_unlock();
}

BrdOomKind brd_oom_unrecovered_since(uint64_t mark)
{
    BrdOomKind kind = BRD_OOM_KIND_NONE;
    uint64_t best = UINT64_MAX;
    oom_lock();
    for (int i = 0; i < OOM_RING; i++) {
        const OomEntry *e = &g_ring[i];
        if (e->seq > mark && !e->recovered
            && e->kind != BRD_OOM_KIND_INTERNAL
            && e->seq < best) {
            best = e->seq;
            kind = e->kind;
        }
    }
    for (int i = 0; i < g_carry_n; i++) {
        const OomEntry *e = &g_carry[i];
        if (e->seq > mark && !e->recovered
            && e->kind != BRD_OOM_KIND_INTERNAL
            && e->seq < best) {
            best = e->seq;
            kind = e->kind;
        }
    }
    oom_unlock();
    return kind;
}
