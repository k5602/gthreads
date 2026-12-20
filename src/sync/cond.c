#include <string.h>

#include "gthreads/gthreads.h"
#include "runtime_state.h"
#include "wait_queue.h"

typedef struct
{
    uint32_t initialized;
    gth_wait_queue_t wq;
} gth_cond_impl_t;

_Static_assert(sizeof(gth_cond_impl_t) <= sizeof(gth_cond_t),
               "cond impl must fit in opaque storage");

static gth_cond_impl_t *gth_cond_impl(gth_cond_t *c)
{
    return (gth_cond_impl_t *)c;
}

gth_status_t gth_cond_init(gth_cond_t *c)
{
    if (c == NULL)
    {
        return GTH_EINVAL;
    }

    memset(c, 0, sizeof(*c));
    gth_cond_impl_t *impl = gth_cond_impl(c);
    impl->initialized = 1U;
    gth_wq_init(&impl->wq);
    return GTH_OK;
}

gth_status_t gth_cond_wait(gth_cond_t *c, gth_mutex_t *m)
{
    if (c == NULL || m == NULL)
    {
        return GTH_EINVAL;
    }

    gth_cond_impl_t *impl = gth_cond_impl(c);
    if (impl->initialized == 0U)
    {
        return GTH_ESTATE;
    }

    size_t my_slot = gth_thread_current_slot_index();
    if (my_slot >= GTH_MAX_THREADS)
    {
        return GTH_ESTATE;
    }

    /* Unlock first (cooperative: no context switch can happen before we block). */
    gth_status_t status = gth_mutex_unlock(m);
    if (status != GTH_OK)
    {
        return status;
    }

    gth_wq_enqueue(&impl->wq, my_slot);
    gth_trace_cond_wait(gth_thread_self(), (const void *)c);
    gth_thread_block_reason(GTH_BLOCK_REASON_COND);

    return gth_mutex_lock(m);
}

gth_status_t gth_cond_signal(gth_cond_t *c)
{
    if (c == NULL)
    {
        return GTH_EINVAL;
    }

    gth_cond_impl_t *impl = gth_cond_impl(c);
    if (impl->initialized == 0U)
    {
        return GTH_ESTATE;
    }

    if (!gth_wq_is_empty(&impl->wq))
    {
        uint8_t waiter_slot = gth_wq_dequeue(&impl->wq);
        if (waiter_slot != GTH_WQ_NONE)
        {
            gth_tid_t target_tid = gth_runtime_state()->threads[waiter_slot].tid;
            gth_trace_cond_signal(gth_thread_self(), (const void *)c, target_tid);
            gth_thread_unblock_slot((size_t)waiter_slot);
        }
    }

    return GTH_OK;
}

gth_status_t gth_cond_broadcast(gth_cond_t *c)
{
    if (c == NULL)
    {
        return GTH_EINVAL;
    }

    gth_cond_impl_t *impl = gth_cond_impl(c);
    if (impl->initialized == 0U)
    {
        return GTH_ESTATE;
    }

    uint32_t wake_count = 0U;
    while (!gth_wq_is_empty(&impl->wq))
    {
        uint8_t waiter_slot = gth_wq_dequeue(&impl->wq);
        if (waiter_slot != GTH_WQ_NONE)
        {
            wake_count += 1U;
            gth_thread_unblock_slot((size_t)waiter_slot);
        }
    }
    gth_trace_cond_broadcast(gth_thread_self(), (const void *)c, wake_count);

    return GTH_OK;
}

gth_status_t gth_cond_destroy(gth_cond_t *c)
{
    if (c == NULL)
    {
        return GTH_EINVAL;
    }

    gth_cond_impl_t *impl = gth_cond_impl(c);
    if (impl->initialized == 0U)
    {
        return GTH_ESTATE;
    }

    if (!gth_wq_is_empty(&impl->wq))
    {
        return GTH_EBUSY;
    }

    memset(c, 0, sizeof(*c));
    return GTH_OK;
}
