#include <stddef.h>
#include <string.h>

#include "gthreads/gthreads.h"
#include "runtime_state.h"

void gth_wq_enqueue(gth_wait_queue_t *wq, size_t slot_index)
{
    gth_runtime_state_t *state = gth_runtime_state();

    if (wq == NULL || slot_index >= GTH_MAX_THREADS)
    {
        return;
    }

    gth_thread_record_t *thread = &state->threads[slot_index];
    uint8_t slot = (uint8_t)slot_index;

    thread->wait_prev = wq->tail;
    thread->wait_next = GTH_WQ_NONE;
    thread->wait_queue = wq;

    if (wq->tail != GTH_WQ_NONE)
    {
        state->threads[wq->tail].wait_next = slot;
    }
    else
    {
        wq->head = slot;
    }

    wq->tail = slot;
    wq->count += 1U;
}

uint8_t gth_wq_dequeue(gth_wait_queue_t *wq)
{
    gth_runtime_state_t *state = gth_runtime_state();

    if (wq == NULL || wq->head == GTH_WQ_NONE)
    {
        return GTH_WQ_NONE;
    }

    uint8_t slot = wq->head;
    gth_thread_record_t *thread = &state->threads[slot];

    wq->head = thread->wait_next;
    if (wq->head != GTH_WQ_NONE)
    {
        state->threads[wq->head].wait_prev = GTH_WQ_NONE;
    }
    else
    {
        wq->tail = GTH_WQ_NONE;
    }

    wq->count -= 1U;
    thread->wait_prev = GTH_WQ_NONE;
    thread->wait_next = GTH_WQ_NONE;
    thread->wait_queue = NULL;
    return slot;
}

int gth_wq_remove(gth_wait_queue_t *wq, size_t slot_index)
{
    gth_runtime_state_t *state = gth_runtime_state();

    if (wq == NULL || slot_index >= GTH_MAX_THREADS)
    {
        return 0;
    }

    gth_thread_record_t *thread = &state->threads[slot_index];
    if (thread->wait_queue != wq)
    {
        return 0;
    }

    if (thread->wait_prev != GTH_WQ_NONE)
    {
        state->threads[thread->wait_prev].wait_next = thread->wait_next;
    }
    else
    {
        wq->head = thread->wait_next;
    }

    if (thread->wait_next != GTH_WQ_NONE)
    {
        state->threads[thread->wait_next].wait_prev = thread->wait_prev;
    }
    else
    {
        wq->tail = thread->wait_prev;
    }

    wq->count -= 1U;
    thread->wait_prev = GTH_WQ_NONE;
    thread->wait_next = GTH_WQ_NONE;
    thread->wait_queue = NULL;
    return 1;
}

void gth_thread_wake_joiners(gth_runtime_state_t *state, gth_thread_record_t *thread)
{
    if (state == NULL || thread == NULL)
    {
        return;
    }

    while (!gth_wq_is_empty(&thread->join_wq))
    {
        uint8_t joiner_slot = gth_wq_dequeue(&thread->join_wq);
        if (joiner_slot != GTH_WQ_NONE)
        {
            gth_thread_unblock_slot((size_t)joiner_slot);
        }
    }
}

static void gth_thread_release_slot(gth_runtime_state_t *state, gth_thread_record_t *thread)
{
    if (state == NULL || thread == NULL)
    {
        return;
    }

    gth_stack_free(&thread->stack);
    memset(thread, 0, sizeof(*thread));
    thread->state = GTH_THREAD_EMPTY;
}

gth_status_t gth_thread_create(gth_tid_t *out_tid, const gth_thread_attr_t *attr, gth_thread_fn fn,
                               void *arg)
{
    gth_runtime_state_t *state = gth_runtime_state();

    if (!state->initialized)
    {
        return GTH_ESTATE;
    }
    if (out_tid == NULL || fn == NULL)
    {
        return GTH_EINVAL;
    }

    gth_thread_record_t *slot = gth_runtime_alloc_thread_slot(state);
    if (slot == NULL)
    {
        return GTH_ENOMEM;
    }

    memset(slot, 0, sizeof(*slot));
    slot->slot_index = (size_t)(slot - state->threads);
    slot->tid = state->next_tid++;
    slot->fn = fn;
    slot->arg = arg;
    slot->retval = NULL;
    slot->state = GTH_THREAD_READY;
    slot->priority = (attr != NULL) ? attr->priority : 0U;
    slot->wait_prev = GTH_WQ_NONE;
    slot->wait_next = GTH_WQ_NONE;
    slot->wait_queue = NULL;
    gth_wq_init(&slot->join_wq);

    gth_status_t status = gth_stack_allocate(state->config.stack_size_bytes, &slot->stack);
    if (status != GTH_OK)
    {
        memset(slot, 0, sizeof(*slot));
        slot->state = GTH_THREAD_EMPTY;
        return status;
    }

    status = gth_context_init_thread(&slot->ctx, &slot->stack, slot->slot_index);
    if (status != GTH_OK)
    {
        gth_stack_free(&slot->stack);
        memset(slot, 0, sizeof(*slot));
        slot->state = GTH_THREAD_EMPTY;
        return status;
    }

    *out_tid = slot->tid;
    gth_trace_thread_create(slot->tid);
    return GTH_OK;
}

gth_status_t gth_thread_yield(void)
{
    gth_runtime_state_t *state = gth_runtime_state();
    if (!state->initialized)
    {
        return GTH_ESTATE;
    }

    if (state->current_tid == 0U)
    {
        return gth_scheduler_run_next();
    }

    if (state->current_slot >= GTH_MAX_THREADS)
    {
        return GTH_ESTATE;
    }

    gth_thread_record_t *current = &state->threads[state->current_slot];
    if (current->state == GTH_THREAD_CANCELED)
    {
        state->current_tid = 0U;
        state->current_slot = GTH_MAX_THREADS;
        gth_context_switch_to_scheduler(state, NULL);
    }

    gth_trace_thread_yield(state->current_tid);

    current->state = GTH_THREAD_READY;
    gth_context_switch_to_scheduler(state, &current->ctx);
    return GTH_OK;
}

gth_status_t gth_thread_join(gth_tid_t tid, void **retval)
{
    gth_runtime_state_t *state = gth_runtime_state();

    if (!state->initialized)
    {
        return GTH_ESTATE;
    }
    if (tid == 0U)
    {
        return GTH_EINVAL;
    }
    if (tid == state->current_tid)
    {
        return GTH_ESTATE;
    }

    gth_thread_record_t *thread = gth_runtime_find_thread(state, tid);
    if (thread == NULL)
    {
        return GTH_ENOTFOUND;
    }

    if (!gth_thread_is_terminal(thread->state))
    {
        if (state->current_tid == 0U)
        {
            gth_status_t status = gth_scheduler_run_until(tid);
            if (status != GTH_OK)
            {
                return status;
            }
        }
        else
        {
            size_t my_slot = state->current_slot;
            if (my_slot >= GTH_MAX_THREADS)
            {
                return GTH_ESTATE;
            }
            gth_wq_enqueue(&thread->join_wq, my_slot);
            gth_thread_block_reason(GTH_BLOCK_REASON_JOIN);
        }

        thread = gth_runtime_find_thread(state, tid);
        if (thread == NULL)
        {
            return GTH_ENOTFOUND;
        }
    }

    if (retval != NULL)
    {
        *retval = thread->retval;
    }

    gth_thread_release_slot(state, thread);
    return GTH_OK;
}

gth_status_t gth_thread_cancel(gth_tid_t tid)
{
    gth_runtime_state_t *state = gth_runtime_state();

    if (!state->initialized)
    {
        return GTH_ESTATE;
    }
    if (tid == 0U)
    {
        return GTH_EINVAL;
    }

    gth_thread_record_t *thread = gth_runtime_find_thread(state, tid);
    if (thread == NULL)
    {
        return GTH_ENOTFOUND;
    }
    if (gth_thread_is_terminal(thread->state))
    {
        return GTH_ESTATE;
    }

    gth_trace_thread_cancel(tid);

    if (thread->wait_queue != NULL)
    {
        gth_wq_remove(thread->wait_queue, thread->slot_index);
    }

    gth_handoff_kind_t handoff_kind = thread->handoff_kind;
    void *handoff_sync = thread->handoff_sync;
    thread->handoff_kind = GTH_HANDOFF_NONE;
    thread->handoff_sync = NULL;

    thread->state = GTH_THREAD_CANCELED;
    thread->retval = NULL;

    if (handoff_kind == GTH_HANDOFF_MUTEX && handoff_sync != NULL)
    {
        gth_mutex_cancel_handoff((gth_mutex_t *)handoff_sync, tid);
    }
    else if (handoff_kind == GTH_HANDOFF_SEM && handoff_sync != NULL)
    {
        gth_sem_cancel_handoff((gth_sem_t *)handoff_sync);
    }

    gth_thread_wake_joiners(state, thread);

    /* Self-cancel exits immediately rather than returning to canceled code. */
    if (tid == state->current_tid)
    {
        state->current_tid = 0U;
        state->current_slot = GTH_MAX_THREADS;
        gth_context_switch_to_scheduler(state, NULL);
    }

    return GTH_OK;
}

gth_status_t gth_thread_block_reason(gth_block_reason_t reason)
{
    gth_runtime_state_t *state = gth_runtime_state();

    if (state == NULL || !state->initialized || state->current_tid == 0U ||
        state->current_slot >= GTH_MAX_THREADS)
    {
        return GTH_ESTATE;
    }

    gth_thread_record_t *current = &state->threads[state->current_slot];

    gth_trace_thread_block(state->current_tid, reason);

    current->state = GTH_THREAD_BLOCKED;
    gth_context_switch_to_scheduler(state, &current->ctx);
    return GTH_OK;
}

gth_status_t gth_thread_block(void)
{
    return gth_thread_block_reason(GTH_BLOCK_REASON_NONE);
}

gth_status_t gth_thread_unblock_slot(size_t slot_index)
{
    gth_runtime_state_t *state = gth_runtime_state();

    if (state == NULL || !state->initialized)
    {
        return GTH_ESTATE;
    }

    if (slot_index >= GTH_MAX_THREADS)
    {
        return GTH_EINVAL;
    }

    gth_thread_record_t *thread = &state->threads[slot_index];
    if (thread->state != GTH_THREAD_BLOCKED)
    {
        return GTH_ESTATE;
    }

    thread->state = GTH_THREAD_READY;
    gth_trace_thread_unblock(thread->tid);
    return GTH_OK;
}

gth_tid_t gth_thread_self(void)
{
    gth_runtime_state_t *state = gth_runtime_state();
    if (state == NULL || !state->initialized)
    {
        return 0U;
    }
    return state->current_tid;
}

size_t gth_thread_current_slot_index(void)
{
    gth_runtime_state_t *state = gth_runtime_state();

    if (state == NULL || !state->initialized || state->current_tid == 0U)
    {
        return GTH_MAX_THREADS;
    }

    return state->current_slot;
}
