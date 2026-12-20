#include <stddef.h>

#include "runtime_state.h"

/*
 * Pick the next READY thread according to policy.
 * Both RR and Priority scan starting after last_rr_slot so equal-priority
 * threads round-robin fairly without starving lower slots.
 */
static gth_thread_record_t *gth_scheduler_pick_ready_thread(gth_runtime_state_t *state)
{
    if (state == NULL)
    {
        return NULL;
    }

    size_t start = (state->last_rr_slot + 1U) % GTH_MAX_THREADS;

    if (state->config.policy == GTH_SCHED_RR)
    {
        for (size_t i = 0; i < GTH_MAX_THREADS; ++i)
        {
            size_t idx = (start + i) % GTH_MAX_THREADS;
            gth_thread_record_t *candidate = &state->threads[idx];
            if (candidate->state == GTH_THREAD_READY)
            {
                state->last_rr_slot = idx;
                return candidate;
            }
        }
        return NULL;
    }

    /* Priority scheduling with round-robin tie-breaking */
    gth_thread_record_t *best = NULL;
    for (size_t i = 0; i < GTH_MAX_THREADS; ++i)
    {
        size_t idx = (start + i) % GTH_MAX_THREADS;
        gth_thread_record_t *candidate = &state->threads[idx];

        if (candidate->state != GTH_THREAD_READY)
        {
            continue;
        }

        if (best == NULL || candidate->priority > best->priority)
        {
            best = candidate;
        }
    }

    if (best != NULL)
    {
        state->last_rr_slot = best->slot_index;
    }

    return best;
}

gth_thread_record_t *gth_scheduler_pick_ready_thread_mode(gth_runtime_state_t *state)
{
    if (state == NULL)
    {
        return NULL;
    }

    if (state->mode == GTH_MODE_REPLAY && state->replay != NULL)
    {
        return gth_replay_next_thread(state);
    }

    gth_thread_record_t *normal_choice = gth_scheduler_pick_ready_thread(state);

    if (state->mode == GTH_MODE_FUZZ && state->fuzz != NULL)
    {
        return gth_fuzz_pick_thread(state, normal_choice);
    }

    return normal_choice;
}

gth_status_t gth_scheduler_set_mode(gth_scheduler_mode_t mode)
{
    gth_runtime_state_t *state = gth_runtime_state();

    if (state == NULL || !state->initialized)
    {
        return GTH_ESTATE;
    }

    if (state->mode == GTH_MODE_RECORD && state->trace != NULL)
    {
        gth_trace_cleanup();
    }

    if (state->mode == GTH_MODE_REPLAY && state->replay != NULL)
    {
        gth_replay_cleanup();
    }

    if (state->mode == GTH_MODE_FUZZ && state->fuzz != NULL)
    {
        gth_fuzz_cleanup();
    }

    state->mode = mode;

    if (mode == GTH_MODE_RECORD)
    {
        gth_status_t status = gth_trace_init();
        if (status != GTH_OK && status != GTH_ESTATE)
        {
            state->mode = GTH_MODE_NORMAL;
            return status;
        }
    }

    if (mode == GTH_MODE_FUZZ)
    {
        uint64_t seed = state->config.replay_seed;
        if (seed == 0U)
        {
            seed = 123456789ULL;
        }

        gth_status_t status = gth_fuzz_init(seed);
        if (status != GTH_OK)
        {
            state->mode = GTH_MODE_NORMAL;
            return status;
        }
    }

    return GTH_OK;
}

gth_status_t gth_scheduler_run_next(void)
{
    gth_runtime_state_t *state = gth_runtime_state();

    if (state == NULL || !state->initialized)
    {
        return GTH_ESTATE;
    }

    gth_thread_record_t *thread = gth_scheduler_pick_ready_thread_mode(state);
    if (thread == NULL)
    {
        return GTH_ENOTFOUND;
    }

    gth_tid_t previous_tid = state->current_tid;
    size_t previous_slot = state->current_slot;

    if (state->mode == GTH_MODE_RECORD || gth_trace_is_active())
    {
        gth_trace_context_switch(previous_tid, thread->tid);
    }

    thread->state = GTH_THREAD_RUNNING;
    state->current_tid = thread->tid;
    state->current_slot = thread->slot_index;
    state->context_switches += 1U;

    gth_context_switch_to_thread(state, thread);

    state->current_tid = previous_tid;
    state->current_slot = previous_slot;

    return GTH_OK;
}

gth_status_t gth_scheduler_run_until(gth_tid_t tid)
{
    gth_runtime_state_t *state = gth_runtime_state();

    if (state == NULL || !state->initialized)
    {
        return GTH_ESTATE;
    }
    if (tid == state->current_tid && tid != 0U)
    {
        return GTH_ESTATE;
    }

    gth_thread_record_t *target = gth_runtime_find_thread(state, tid);
    if (target == NULL)
    {
        return GTH_ENOTFOUND;
    }

    while (!gth_thread_is_terminal(target->state))
    {
        gth_status_t status = gth_scheduler_run_next();
        if (status == GTH_ENOTFOUND)
        {
            return GTH_EBUSY;
        }
        if (status != GTH_OK)
        {
            return status;
        }
    }

    return GTH_OK;
}
