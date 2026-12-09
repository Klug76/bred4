#ifndef TEST_THREADS_H
#define TEST_THREADS_H

/*
 * Minimal C11 <threads.h> stand-in for Apple clang, which defines
 * __STDC_NO_THREADS__. Tests keep the standard names, so their bodies
 * stay platform-neutral.
 */

#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>

typedef pthread_t thrd_t;
typedef int (*thrd_start_t)(void *);

enum { thrd_success = 0, thrd_error = -1 };

typedef struct {
    thrd_start_t fn;
    void        *arg;
} TestThreadStart;

static void *test_thread_tramp(void *p)
{
    TestThreadStart s = *(TestThreadStart *)p;
    free(p);
    return (void *)(intptr_t)s.fn(s.arg);
}

static int test_thrd_create(thrd_t *thr, thrd_start_t fn, void *arg)
{
    TestThreadStart *s = (TestThreadStart *)malloc(sizeof *s);
    if (!s) return thrd_error;
    s->fn = fn;
    s->arg = arg;
    if (pthread_create(thr, NULL, test_thread_tramp, s) != 0) {
        free(s);
        return thrd_error;
    }
    return thrd_success;
}

static int test_thrd_join(thrd_t thr, int *res)
{
    void *ret = NULL;
    if (pthread_join(thr, &ret) != 0) return thrd_error;
    if (res) *res = (int)(intptr_t)ret;
    return thrd_success;
}

#define thrd_create(thr, fn, arg) test_thrd_create((thr), (fn), (arg))
#define thrd_join(thr, res)       test_thrd_join((thr), (res))

#endif
