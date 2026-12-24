#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <cmocka.h>

#include "gthreads/gthreads.h"
#include "test_support.h"

static volatile int g_mutex_shared_counter;
static gth_mutex_t g_test_mutex;

static void *mutex_increment_fn(void *arg)
{
    (void)arg;
    gth_mutex_lock(&g_test_mutex);
    int tmp = g_mutex_shared_counter;
    gth_thread_yield();
    g_mutex_shared_counter = tmp + 1;
    gth_mutex_unlock(&g_test_mutex);
    return NULL;
}

void test_mutex_mutual_exclusion_with_contention(void **state)
{
    gth_runtime_config_t cfg = gth_test_make_rr_config(42);
    gth_tid_t tids[5];
    int rc;

    (void)state;

    rc = gth_runtime_init(&cfg);
    assert_int_equal(rc, GTH_OK);

    rc = gth_mutex_init(&g_test_mutex);
    assert_int_equal(rc, GTH_OK);

    g_mutex_shared_counter = 0;

    for (int i = 0; i < 5; ++i)
    {
        rc = gth_thread_create(&tids[i], NULL, mutex_increment_fn, NULL);
        assert_int_equal(rc, GTH_OK);
    }

    for (int i = 0; i < 5; ++i)
    {
        rc = gth_thread_join(tids[i], NULL);
        assert_int_equal(rc, GTH_OK);
    }

    assert_int_equal(g_mutex_shared_counter, 5);

    rc = gth_mutex_destroy(&g_test_mutex);
    assert_int_equal(rc, GTH_OK);

    rc = gth_runtime_shutdown();
    assert_int_equal(rc, GTH_OK);
}

void test_mutex_trylock_returns_busy_when_held(void **state)
{
    gth_runtime_config_t cfg = gth_test_make_rr_config(1);
    int rc;

    (void)state;

    rc = gth_runtime_init(&cfg);
    assert_int_equal(rc, GTH_OK);

    gth_mutex_t m;
    rc = gth_mutex_init(&m);
    assert_int_equal(rc, GTH_OK);

    rc = gth_mutex_lock(&m);
    assert_int_equal(rc, GTH_OK);

    rc = gth_mutex_trylock(&m);
    assert_int_equal(rc, GTH_EBUSY);

    rc = gth_mutex_unlock(&m);
    assert_int_equal(rc, GTH_OK);

    rc = gth_mutex_trylock(&m);
    assert_int_equal(rc, GTH_OK);

    rc = gth_mutex_unlock(&m);
    assert_int_equal(rc, GTH_OK);

    rc = gth_mutex_destroy(&m);
    assert_int_equal(rc, GTH_OK);

    rc = gth_runtime_shutdown();
    assert_int_equal(rc, GTH_OK);
}

static volatile int g_mutex_block_flag;
static gth_mutex_t g_mutex_block_m;

static void *mutex_blocker_fn(void *arg)
{
    (void)arg;
    gth_mutex_lock(&g_mutex_block_m);
    g_mutex_block_flag = 1;
    gth_thread_yield();
    gth_mutex_unlock(&g_mutex_block_m);
    return NULL;
}

static void *mutex_waiter_fn(void *arg)
{
    (void)arg;
    gth_status_t status = gth_mutex_lock(&g_mutex_block_m);
    assert_int_equal(status, GTH_OK);
    g_mutex_block_flag = 2;
    gth_mutex_unlock(&g_mutex_block_m);
    return NULL;
}

void test_mutex_blocking_on_contention(void **state)
{
    gth_runtime_config_t cfg = gth_test_make_rr_config(7);
    gth_tid_t blocker, waiter;
    int rc;

    (void)state;

    rc = gth_runtime_init(&cfg);
    assert_int_equal(rc, GTH_OK);

    rc = gth_mutex_init(&g_mutex_block_m);
    assert_int_equal(rc, GTH_OK);

    g_mutex_block_flag = 0;

    rc = gth_thread_create(&blocker, NULL, mutex_blocker_fn, NULL);
    assert_int_equal(rc, GTH_OK);

    rc = gth_thread_create(&waiter, NULL, mutex_waiter_fn, NULL);
    assert_int_equal(rc, GTH_OK);

    rc = gth_thread_join(blocker, NULL);
    assert_int_equal(rc, GTH_OK);

    assert_int_equal(g_mutex_block_flag, 1);

    rc = gth_thread_join(waiter, NULL);
    assert_int_equal(rc, GTH_OK);

    assert_int_equal(g_mutex_block_flag, 2);

    rc = gth_mutex_destroy(&g_mutex_block_m);
    assert_int_equal(rc, GTH_OK);

    rc = gth_runtime_shutdown();
    assert_int_equal(rc, GTH_OK);
}

void test_mutex_init_destroy_cycle(void **state)
{
    gth_runtime_config_t cfg = gth_test_make_rr_config(1);
    gth_mutex_t m;
    int rc;

    (void)state;

    rc = gth_runtime_init(&cfg);
    assert_int_equal(rc, GTH_OK);

    for (int i = 0; i < 10; ++i)
    {
        rc = gth_mutex_init(&m);
        assert_int_equal(rc, GTH_OK);

        rc = gth_mutex_lock(&m);
        assert_int_equal(rc, GTH_OK);

        rc = gth_mutex_unlock(&m);
        assert_int_equal(rc, GTH_OK);

        rc = gth_mutex_destroy(&m);
        assert_int_equal(rc, GTH_OK);
    }

    rc = gth_runtime_shutdown();
    assert_int_equal(rc, GTH_OK);
}

void test_mutex_rejects_null(void **state)
{
    (void)state;
    assert_int_equal(gth_mutex_init(NULL), GTH_EINVAL);
    assert_int_equal(gth_mutex_lock(NULL), GTH_EINVAL);
    assert_int_equal(gth_mutex_trylock(NULL), GTH_EINVAL);
    assert_int_equal(gth_mutex_unlock(NULL), GTH_EINVAL);
    assert_int_equal(gth_mutex_destroy(NULL), GTH_EINVAL);
}

void test_mutex_high_contention_over_52_threads(void **state)
{
    (void)state;

    enum
    {
        num_threads = 64
    };

    gth_runtime_config_t cfg = gth_test_make_rr_config(43);
    gth_tid_t tids[num_threads];

    assert_int_equal(gth_runtime_init(&cfg), GTH_OK);
    assert_int_equal(gth_mutex_init(&g_test_mutex), GTH_OK);
    g_mutex_shared_counter = 0;

    for (int i = 0; i < num_threads; ++i)
    {
        assert_int_equal(gth_thread_create(&tids[i], NULL, mutex_increment_fn, NULL), GTH_OK);
    }

    for (int i = 0; i < num_threads; ++i)
    {
        assert_int_equal(gth_thread_join(tids[i], NULL), GTH_OK);
    }

    assert_int_equal(g_mutex_shared_counter, num_threads);
    assert_int_equal(gth_mutex_destroy(&g_test_mutex), GTH_OK);
    assert_int_equal(gth_runtime_shutdown(), GTH_OK);
}

static void *unlock_stealer_fn(void *arg)
{
    gth_status_t *out = (gth_status_t *)arg;
    *out = gth_mutex_unlock(&g_test_mutex);
    return NULL;
}

void test_mutex_main_owner_cannot_be_unlocked_by_green_thread(void **state)
{
    (void)state;

    gth_runtime_config_t cfg = gth_test_make_rr_config(44);
    gth_tid_t tid = 0U;
    gth_status_t steal_rc = GTH_OK;

    assert_int_equal(gth_runtime_init(&cfg), GTH_OK);
    assert_int_equal(gth_mutex_init(&g_test_mutex), GTH_OK);
    assert_int_equal(gth_mutex_lock(&g_test_mutex), GTH_OK);

    assert_int_equal(gth_thread_create(&tid, NULL, unlock_stealer_fn, &steal_rc), GTH_OK);
    assert_int_equal(gth_thread_join(tid, NULL), GTH_OK);
    assert_int_equal(steal_rc, GTH_ESTATE);

    assert_int_equal(gth_mutex_unlock(&g_test_mutex), GTH_OK);
    assert_int_equal(gth_mutex_destroy(&g_test_mutex), GTH_OK);
    assert_int_equal(gth_runtime_shutdown(), GTH_OK);
}

static void *cancelable_mutex_waiter_fn(void *arg)
{
    (void)arg;
    gth_mutex_lock(&g_test_mutex);
    gth_mutex_unlock(&g_test_mutex);
    return (void *)0x1;
}

void test_mutex_cancel_blocked_waiter_cleans_queue(void **state)
{
    (void)state;

    gth_runtime_config_t cfg = gth_test_make_rr_config(45);
    gth_tid_t waiter = 0U;
    void *retval = (void *)0x1;

    assert_int_equal(gth_runtime_init(&cfg), GTH_OK);
    assert_int_equal(gth_mutex_init(&g_test_mutex), GTH_OK);
    assert_int_equal(gth_mutex_lock(&g_test_mutex), GTH_OK);

    assert_int_equal(gth_thread_create(&waiter, NULL, cancelable_mutex_waiter_fn, NULL), GTH_OK);
    assert_int_equal(gth_thread_yield(), GTH_OK);

    /* Waiter is now blocked on g_test_mutex; cancel must unlink it cleanly. */
    assert_int_equal(gth_thread_cancel(waiter), GTH_OK);
    assert_int_equal(gth_thread_join(waiter, &retval), GTH_OK);
    assert_null(retval);

    assert_int_equal(gth_mutex_unlock(&g_test_mutex), GTH_OK);
    assert_int_equal(gth_mutex_destroy(&g_test_mutex), GTH_OK);
    assert_int_equal(gth_runtime_shutdown(), GTH_OK);
}

static void *mutex_handoff_waiter_fn(void *arg)
{
    int *acquired = (int *)arg;
    assert_int_equal(gth_mutex_lock(&g_test_mutex), GTH_OK);
    *acquired = 1;
    assert_int_equal(gth_mutex_unlock(&g_test_mutex), GTH_OK);
    return NULL;
}

void test_mutex_cancel_woken_waiter_wakes_next(void **state)
{
    (void)state;

    gth_runtime_config_t cfg = gth_test_make_rr_config(46);
    gth_tid_t w1 = 0U;
    gth_tid_t w2 = 0U;
    int got1 = 0;
    int got2 = 0;

    assert_int_equal(gth_runtime_init(&cfg), GTH_OK);
    assert_int_equal(gth_mutex_init(&g_test_mutex), GTH_OK);
    assert_int_equal(gth_mutex_lock(&g_test_mutex), GTH_OK);

    assert_int_equal(gth_thread_create(&w1, NULL, mutex_handoff_waiter_fn, &got1), GTH_OK);
    assert_int_equal(gth_thread_create(&w2, NULL, mutex_handoff_waiter_fn, &got2), GTH_OK);

    /* Let both waiters block on g_test_mutex. */
    assert_int_equal(gth_thread_yield(), GTH_OK);
    assert_int_equal(gth_thread_yield(), GTH_OK);

    /* Unlock hands ownership to w1; canceling w1 before it runs must forward to w2. */
    assert_int_equal(gth_mutex_unlock(&g_test_mutex), GTH_OK);
    assert_int_equal(gth_thread_cancel(w1), GTH_OK);

    assert_int_equal(gth_thread_join(w1, NULL), GTH_OK);
    assert_int_equal(gth_thread_join(w2, NULL), GTH_OK);
    assert_int_equal(got1, 0);
    assert_int_equal(got2, 1);

    assert_int_equal(gth_mutex_destroy(&g_test_mutex), GTH_OK);
    assert_int_equal(gth_runtime_shutdown(), GTH_OK);
}
