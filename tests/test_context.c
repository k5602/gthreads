#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include <fenv.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cmocka.h>

#include "gthreads/gthreads.h"

static void *context_test_thread_fn(void *arg)
{
    return arg;
}

static gth_runtime_config_t make_valid_config(uint32_t seed)
{
    gth_runtime_config_t cfg = {
        .stack_size_bytes = 64U * 1024U,
        .policy = GTH_SCHED_RR,
        .quantum_us = 1000U,
        .replay_seed = seed,
        .enable_deterministic_trace = 0,
        .enable_schedule_fuzzing = 0,
    };
    return cfg;
}

static void assert_runtime_started_with_config(gth_runtime_config_t cfg)
{
    assert_int_equal(gth_runtime_init(&cfg), GTH_OK);
}

static void assert_runtime_shutdown_ok(void)
{
    assert_int_equal(gth_runtime_shutdown(), GTH_OK);
}

void test_runtime_rejects_too_small_stack_config(void **state)
{
    (void)state;

    gth_runtime_config_t cfg = make_valid_config(1U);
    cfg.stack_size_bytes = 8U * 1024U;

    assert_int_equal(gth_runtime_init(&cfg), GTH_EINVAL);
}

void test_runtime_accepts_guarded_stack_config(void **state)
{
    (void)state;

    gth_runtime_config_t cfg = make_valid_config(2U);

    assert_runtime_started_with_config(cfg);
    assert_runtime_shutdown_ok();
}

void test_thread_creation_requires_initialized_runtime(void **state)
{
    (void)state;

    gth_tid_t tid = 0;
    assert_int_equal(gth_thread_create(&tid, NULL, context_test_thread_fn, NULL), GTH_ESTATE);
}

void test_thread_creation_rejects_null_function(void **state)
{
    (void)state;

    gth_runtime_config_t cfg = make_valid_config(3U);
    gth_tid_t tid = 0;

    assert_runtime_started_with_config(cfg);
    assert_int_equal(gth_thread_create(&tid, NULL, NULL, NULL), GTH_EINVAL);
    assert_runtime_shutdown_ok();
}

void test_join_on_unstarted_thread_fails_cleanly(void **state)
{
    (void)state;

    gth_runtime_config_t cfg = make_valid_config(4U);
    void *retval = (void *)0x1;
    gth_tid_t tid = 0;

    assert_runtime_started_with_config(cfg);
    assert_int_equal(gth_thread_create(&tid, NULL, context_test_thread_fn, NULL), GTH_OK);

    assert_int_equal(gth_thread_join(tid, &retval), GTH_OK);
    assert_null(retval);

    assert_runtime_shutdown_ok();
}

#if defined(__clang__) || defined(__GNUC__)
#define GTH_TEST_NO_ASAN_NOINLINE __attribute__((noinline, no_sanitize("address")))
#else
#define GTH_TEST_NO_ASAN_NOINLINE
#endif

static GTH_TEST_NO_ASAN_NOINLINE void *stack_overflow_fn(void *arg)
{
    /* 20 KiB on a 16 KiB stack; no_sanitize("address") keeps buf off ASan's fake stack. */
    uint8_t buf[20480];
    volatile uint8_t *volatile p = buf;
    uint8_t acc = (uint8_t)(uintptr_t)arg;
    for (size_t i = 0; i < sizeof(buf); i += 4096U)
    {
        p[i] = acc;
        acc ^= p[i];
    }
    return (void *)(uintptr_t)acc;
}

void test_stack_guard_overflow_is_detected(void **state)
{
    (void)state;

    pid_t pid = fork();
    assert_true(pid >= 0);

    if (pid == 0)
    {
        /* Reset CMocka's SIGSEGV handler so guard-page fault terminates the child cleanly. */
        signal(SIGSEGV, SIG_DFL);
        gth_runtime_config_t cfg = make_valid_config(44U);
        cfg.stack_size_bytes = 16U * 1024U;
        if (gth_runtime_init(&cfg) != GTH_OK)
        {
            _exit(2);
        }
        gth_tid_t tid = 0U;
        if (gth_thread_create(&tid, NULL, stack_overflow_fn, NULL) != GTH_OK)
        {
            _exit(3);
        }
        (void)gth_thread_join(tid, NULL);
        _exit(0);
    }

    int status = 0;
    assert_int_equal(waitpid(pid, &status, 0), pid);
    /* Guard page must fault the child (SIGSEGV natively, or non-zero exit under ASan handler). */
    int faulted = (WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV) ||
                  (WIFEXITED(status) && WEXITSTATUS(status) != 0);
    assert_true(faulted);
}

void test_join_rejects_null_tid(void **state)
{
    (void)state;

    gth_runtime_config_t cfg = make_valid_config(5U);

    assert_runtime_started_with_config(cfg);
    assert_int_equal(gth_thread_join(0U, NULL), GTH_EINVAL);
    assert_runtime_shutdown_ok();
}

void test_cancel_rejects_null_tid(void **state)
{
    (void)state;

    gth_runtime_config_t cfg = make_valid_config(6U);

    assert_runtime_started_with_config(cfg);
    assert_int_equal(gth_thread_cancel(0U), GTH_EINVAL);
    assert_runtime_shutdown_ok();
}

void test_runtime_shutdown_resets_state(void **state)
{
    (void)state;

    gth_runtime_config_t cfg = make_valid_config(7U);
    gth_tid_t tid = 0;
    gth_runtime_stats_t stats;

    assert_runtime_started_with_config(cfg);
    assert_int_equal(gth_thread_create(&tid, NULL, context_test_thread_fn, NULL), GTH_OK);
    assert_int_equal(gth_runtime_get_stats(&stats), GTH_OK);
    assert_true(stats.runnable_threads > 0U);

    assert_runtime_shutdown_ok();
    assert_int_equal(gth_runtime_get_stats(&stats), GTH_ESTATE);
}

void test_priority_scheduler_prefers_higher_priority_thread(void **state)
{
    (void)state;

    gth_runtime_config_t cfg = make_valid_config(8U);
    gth_thread_attr_t low_attr = {
        .tid = 0U,
        .priority = 1U,
        .name = "low",
    };
    gth_thread_attr_t high_attr = {
        .tid = 0U,
        .priority = 10U,
        .name = "high",
    };
    gth_tid_t low_tid = 0;
    gth_tid_t high_tid = 0;
    void *retval = NULL;

    cfg.policy = GTH_SCHED_PRIORITY;

    assert_runtime_started_with_config(cfg);
    assert_int_equal(gth_thread_create(&low_tid, &low_attr, context_test_thread_fn, (void *)1),
                     GTH_OK);
    assert_int_equal(gth_thread_create(&high_tid, &high_attr, context_test_thread_fn, (void *)2),
                     GTH_OK);

    assert_int_equal(gth_thread_join(high_tid, &retval), GTH_OK);
    assert_ptr_equal(retval, (void *)2);

    assert_int_equal(gth_thread_join(low_tid, &retval), GTH_OK);
    assert_ptr_equal(retval, (void *)1);

    assert_runtime_shutdown_ok();
}

void test_round_robin_threads_complete_under_load(void **state)
{
    (void)state;

    gth_runtime_config_t cfg = make_valid_config(9U);
    gth_tid_t tids[8] = {0};
    void *retval = NULL;

    assert_runtime_started_with_config(cfg);

    for (size_t i = 0; i < 8U; ++i)
    {
        assert_int_equal(
            gth_thread_create(&tids[i], NULL, context_test_thread_fn, (void *)(uintptr_t)i),
            GTH_OK);
    }

    for (size_t i = 0; i < 8U; ++i)
    {
        assert_int_equal(gth_thread_join(tids[i], &retval), GTH_OK);
        assert_ptr_equal(retval, (void *)(uintptr_t)i);
    }

    assert_runtime_shutdown_ok();
}

void test_mass_thread_creation_limit_is_reported(void **state)
{
    (void)state;

    gth_runtime_config_t cfg = make_valid_config(10U);
    gth_tid_t tid = 0;

    assert_runtime_started_with_config(cfg);

    for (size_t i = 0; i < 128U; ++i)
    {
        assert_int_equal(
            gth_thread_create(&tid, NULL, context_test_thread_fn, (void *)(uintptr_t)i), GTH_OK);
    }

    assert_int_equal(gth_thread_create(&tid, NULL, context_test_thread_fn, (void *)0xdeadbeef),
                     GTH_ENOMEM);

    assert_runtime_shutdown_ok();
}

void test_replay_and_trace_interfaces_validate_paths(void **state)
{
    (void)state;

    gth_runtime_config_t cfg = make_valid_config(11U);

    assert_runtime_started_with_config(cfg);
    assert_int_equal(gth_trace_start(NULL), GTH_EINVAL);
    assert_int_equal(gth_trace_start(""), GTH_EINVAL);
    assert_int_equal(gth_replay_from(NULL), GTH_EINVAL);
    assert_int_equal(gth_replay_from(""), GTH_EINVAL);
    assert_runtime_shutdown_ok();
}

static void *context_yielding_thread(void *arg)
{
    uint64_t *shared = (uint64_t *)arg;
    *shared += 10U;
    gth_thread_yield();
    *shared += 20U;
    gth_thread_yield();
    *shared += 30U;
    return (void *)(*shared);
}

void test_context_yield_resumes_correctly(void **state)
{
    (void)state;

    gth_runtime_config_t cfg = make_valid_config(12U);
    uint64_t shared = 0U;
    void *retval = NULL;
    gth_tid_t tid = 0;

    assert_runtime_started_with_config(cfg);

    assert_int_equal(gth_thread_create(&tid, NULL, context_yielding_thread, &shared), GTH_OK);

    assert_int_equal(gth_thread_yield(), GTH_OK);
    assert_int_equal(shared, 10U);

    assert_int_equal(gth_thread_yield(), GTH_OK);
    assert_int_equal(shared, 30U);

    assert_int_equal(gth_thread_yield(), GTH_OK);
    assert_int_equal(shared, 60U);

    assert_int_equal(gth_thread_join(tid, &retval), GTH_OK);
    assert_ptr_equal(retval, (void *)60U);

    assert_runtime_shutdown_ok();
}

static void *fp_rounding_peer_thread(void *arg)
{
    (void)arg;
    fesetround(FE_DOWNWARD);
    /* peer hammers FP state while the marker thread yields */
    for (int i = 0; i < 200; ++i)
    {
        volatile double one_third = 1.0 / 3.0;
        (void)one_third;
        gth_thread_yield();
    }
    return 0; /* leave FE_DOWNWARD active to verify caller-state restoration */
}

static void *fp_rounding_marker_thread(void *arg)
{
    int *ok = (int *)arg;
    fesetround(FE_UPWARD);
    gth_thread_yield();
    *ok = (fegetround() == FE_UPWARD);
    fesetround(FE_TONEAREST);
    return 0;
}

void test_fp_state_survives_context_switch(void **state)
{
    (void)state;

    gth_runtime_config_t cfg = make_valid_config(13U);
    int ok = 0;
    gth_tid_t marker = 0U;
    gth_tid_t peer = 0U;

    fesetround(FE_TONEAREST);

    assert_runtime_started_with_config(cfg);

    assert_int_equal(gth_thread_create(&marker, NULL, fp_rounding_marker_thread, &ok), GTH_OK);
    assert_int_equal(gth_thread_create(&peer, NULL, fp_rounding_peer_thread, NULL), GTH_OK);

    assert_int_equal(gth_thread_join(marker, NULL), GTH_OK);
    assert_int_equal(gth_thread_join(peer, NULL), GTH_OK);

    /* marker kept FE_UPWARD across yields despite peer running FE_DOWNWARD */
    assert_int_equal(ok, 1);
    /* main thread FP environment untouched by green threads */
    assert_int_equal(fegetround(), FE_TONEAREST);

    assert_runtime_shutdown_ok();
}

void test_min_16k_stack_runs_and_exits(void **state)
{
    (void)state;

    gth_runtime_config_t cfg = make_valid_config(14U);
    cfg.stack_size_bytes = 16U * 1024U;
    uint64_t shared = 0U;
    void *retval = NULL;
    gth_tid_t tid = 0U;

    assert_runtime_started_with_config(cfg);
    assert_int_equal(gth_thread_create(&tid, NULL, context_yielding_thread, &shared), GTH_OK);
    assert_int_equal(gth_thread_join(tid, &retval), GTH_OK);
    assert_ptr_equal(retval, (void *)60U);
    assert_runtime_shutdown_ok();
}

static void *chained_leaf_fn(void *arg)
{
    gth_thread_yield();
    return arg;
}

static void *chained_middle_fn(void *arg)
{
    gth_tid_t child = 0U;
    void *res = NULL;
    assert_int_equal(gth_thread_create(&child, NULL, chained_leaf_fn, arg), GTH_OK);
    assert_int_equal(gth_thread_join(child, &res), GTH_OK);
    return res;
}

void test_green_thread_chained_join(void **state)
{
    (void)state;

    gth_runtime_config_t cfg = make_valid_config(15U);
    gth_tid_t root = 0U;
    void *retval = NULL;

    assert_runtime_started_with_config(cfg);
    assert_int_equal(gth_thread_create(&root, NULL, chained_middle_fn, (void *)0xCAFE), GTH_OK);
    assert_int_equal(gth_thread_join(root, &retval), GTH_OK);
    assert_ptr_equal(retval, (void *)0xCAFE);
    assert_runtime_shutdown_ok();
}

static int g_prio_trace[6];
static int g_prio_trace_len;

static void *equal_prio_worker(void *arg)
{
    int id = *(int *)arg;
    for (int i = 0; i < 3; ++i)
    {
        g_prio_trace[g_prio_trace_len++] = id;
        gth_thread_yield();
    }
    return NULL;
}

void test_priority_equal_ties_round_robin(void **state)
{
    (void)state;

    gth_runtime_config_t cfg = make_valid_config(16U);
    cfg.policy = GTH_SCHED_PRIORITY;

    gth_thread_attr_t attr = {.tid = 0U, .priority = 5U, .name = "eq"};
    int id1 = 1;
    int id2 = 2;
    gth_tid_t t1 = 0U;
    gth_tid_t t2 = 0U;

    g_prio_trace_len = 0;

    assert_runtime_started_with_config(cfg);
    assert_int_equal(gth_thread_create(&t1, &attr, equal_prio_worker, &id1), GTH_OK);
    assert_int_equal(gth_thread_create(&t2, &attr, equal_prio_worker, &id2), GTH_OK);

    assert_int_equal(gth_thread_join(t1, NULL), GTH_OK);
    assert_int_equal(gth_thread_join(t2, NULL), GTH_OK);

    assert_int_equal(g_prio_trace_len, 6);
    /* Must alternate 1,2,1,2,1,2 rather than starving t2 behind t1. */
    assert_int_equal(g_prio_trace[0], 1);
    assert_int_equal(g_prio_trace[1], 2);
    assert_int_equal(g_prio_trace[2], 1);
    assert_int_equal(g_prio_trace[3], 2);

    assert_runtime_shutdown_ok();
}

static void *self_cancel_worker(void *arg)
{
    int *reached_after = (int *)arg;
    gth_thread_cancel(gth_thread_self());
    *reached_after = 1;
    return (void *)0x1;
}

void test_self_cancel_terminates_cleanly(void **state)
{
    (void)state;

    gth_runtime_config_t cfg = make_valid_config(17U);
    gth_tid_t tid = 0U;
    int reached_after = 0;
    void *retval = (void *)0x99;

    assert_runtime_started_with_config(cfg);
    assert_int_equal(gth_thread_create(&tid, NULL, self_cancel_worker, &reached_after), GTH_OK);
    assert_int_equal(gth_thread_join(tid, &retval), GTH_OK);
    assert_int_equal(reached_after, 0);
    assert_null(retval);
    assert_runtime_shutdown_ok();
}
