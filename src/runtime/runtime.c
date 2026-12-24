#include <stddef.h>
#include <string.h>

#include "gthreads/gthreads.h"
#include "runtime_state.h"

static gth_runtime_state_t g_state;

gth_runtime_state_t *gth_runtime_state(void)
{
    return &g_state;
}

gth_thread_record_t *gth_runtime_find_thread(gth_runtime_state_t *state, gth_tid_t tid)
{
    if (state == NULL)
    {
        return NULL;
    }

    for (size_t i = 0; i < GTH_MAX_THREADS; ++i)
    {
        if (state->threads[i].state != GTH_THREAD_EMPTY && state->threads[i].tid == tid)
        {
            return &state->threads[i];
        }
    }

    return NULL;
}

gth_thread_record_t *gth_runtime_alloc_thread_slot(gth_runtime_state_t *state)
{
    if (state == NULL)
    {
        return NULL;
    }

    for (size_t i = 0; i < GTH_MAX_THREADS; ++i)
    {
        if (state->threads[i].state == GTH_THREAD_EMPTY)
        {
            return &state->threads[i];
        }
    }

    return NULL;
}

int gth_thread_is_terminal(gth_thread_state_t state)
{
    return (state == GTH_THREAD_DONE || state == GTH_THREAD_CANCELED);
}

static int gth_config_is_valid(const gth_runtime_config_t *config)
{
    if (config == NULL)
    {
        return 0;
    }

    if (config->stack_size_bytes < GTH_MIN_STACK_SIZE ||
        config->stack_size_bytes > GTH_MAX_STACK_SIZE)
    {
        return 0;
    }

    if (config->quantum_us == 0U)
    {
        return 0;
    }

    if (config->policy != GTH_SCHED_RR && config->policy != GTH_SCHED_PRIORITY)
    {
        return 0;
    }

    return 1;
}

void gth_runtime_snapshot_stats(gth_runtime_stats_snapshot_t *snapshot)
{
    if (snapshot == NULL)
    {
        return;
    }

    snapshot->total = 0U;
    snapshot->runnable = 0U;
    snapshot->blocked = 0U;
    snapshot->finished = 0U;

    for (size_t i = 0; i < GTH_MAX_THREADS; ++i)
    {
        const gth_thread_record_t *thread = &g_state.threads[i];

        if (thread->state == GTH_THREAD_EMPTY)
        {
            continue;
        }

        snapshot->total += 1U;

        if (thread->state == GTH_THREAD_READY)
        {
            snapshot->runnable += 1U;
        }
        else if (thread->state == GTH_THREAD_BLOCKED)
        {
            snapshot->blocked += 1U;
        }
        else if (gth_thread_is_terminal(thread->state))
        {
            snapshot->finished += 1U;
        }
    }
}

gth_status_t gth_runtime_init(const gth_runtime_config_t *config)
{
    if (config == NULL || !gth_config_is_valid(config))
    {
        return GTH_EINVAL;
    }

    if (g_state.initialized)
    {
        return GTH_ESTATE;
    }

    memset(&g_state, 0, sizeof(g_state));
    g_state.initialized = 1;
    g_state.config = *config;
    g_state.next_tid = 1U;
    g_state.current_tid = 0U;
    g_state.current_slot = GTH_MAX_THREADS;
    g_state.last_rr_slot = GTH_MAX_THREADS - 1U;

    if (config->enable_schedule_fuzzing)
    {
        gth_status_t status = gth_scheduler_set_mode(GTH_MODE_FUZZ);
        if (status != GTH_OK)
        {
            memset(&g_state, 0, sizeof(g_state));
            return status;
        }
    }

    return GTH_OK;
}

gth_status_t gth_runtime_shutdown(void)
{
    if (!g_state.initialized)
    {
        return GTH_ESTATE;
    }

    if (g_state.trace != NULL)
    {
        gth_trace_cleanup();
    }

    if (g_state.replay != NULL)
    {
        gth_replay_cleanup();
    }

    if (g_state.fuzz != NULL)
    {
        gth_fuzz_cleanup();
    }

    for (size_t i = 0; i < GTH_MAX_THREADS; ++i)
    {
        gth_stack_free(&g_state.threads[i].stack);
    }

    memset(&g_state, 0, sizeof(g_state));
    return GTH_OK;
}

gth_status_t gth_runtime_get_stats(gth_runtime_stats_t *out_stats)
{
    gth_runtime_stats_snapshot_t snapshot;

    if (out_stats == NULL)
    {
        return GTH_EINVAL;
    }

    if (!g_state.initialized)
    {
        return GTH_ESTATE;
    }

    gth_runtime_snapshot_stats(&snapshot);
    out_stats->context_switches = g_state.context_switches;
    out_stats->runnable_threads = snapshot.runnable;
    out_stats->blocked_threads = snapshot.blocked;
    return GTH_OK;
}
