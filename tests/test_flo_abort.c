/*
 * tests/test_flo_abort.c — misuse paths of the shipped (FLO_DEBUG_MODE=0)
 * pool. Run by tests/check_flo_abort.cmake, which expects a non-zero exit
 * and "FloPool invariant:" on stderr. Not a ctest target on its own.
 */

#include "core/flo_pool.h"
#include "test_vmem.h"
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
#ifdef _WIN32
    /* Keep abort() from raising the WER crash dialog: the checker only
     * needs the exit code and the pool's stderr message. */
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    if (argc < 2) return 2;
    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    if (!pool) return 2;

    if (strcmp(argv[1], "double_free") == 0) {
        void **h = flo_try_alloc(pool, 64, 0);
        if (!h) return 2;
        void *p = *h;
        flo_free(pool, p);
        flo_free(pool, p);          /* magic cleared -> invariant */
    } else if (strcmp(argv[1], "foreign_handle") == 0) {
        void **h = flo_try_alloc(pool, 64, 0);
        if (!h) return 2;
        flo_free(pool, (void *)h);  /* a slot address is not block data */
    } else {
        return 2;
    }
    return 0;                       /* not reached */
}
