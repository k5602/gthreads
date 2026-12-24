#include <string.h>

#include "gthreads/gthreads.h"
#include "runtime_state.h"
#include "wait_queue.h"

typedef struct
{
    uint32_t initialized;
    uint32_t count;
    uint32_t pending_handoffs;
    gth_wait_queue_t wq;
} gth_sem_impl_t;

_Static_assert(sizeof(gth_sem_impl_t) <= sizeof(gth_sem_t), "sem impl must fit in opaque storage");

static gth_sem_impl_t *gth_sem_impl(gth_sem_t *s)
{
    return (gth_sem_impl_t *)s;
}

static const gth_sem_impl_t *gth_sem_cimpl(const gth_sem_t *s)
{
    return (const gth_sem_impl_t *)s;
}

gth_status_t gth_sem_init(gth_sem_t *s, uint32_t initial_count)
{
    if (s == NULL)
    {
        return GTH_EINVAL;
    }

    memset(s, 0, sizeof(*s));
    gth_sem_impl_t *impl = gth_sem_impl(s);
    impl->initialized = 1U;
    impl->count = initial_count;
    gth_wq_init(&impl->wq);
    return GTH_OK;
}

gth_status_t gth_sem_wait(gth_sem_t *s)
{
    if (s == NULL)
    {
        return GTH_EINVAL;
    }

    gth_sem_impl_t *impl = gth_sem_impl(s);
    if (impl->initialized == 0U)
    {
        return GTH_ESTATE;
    }

    if (impl->count == 0U)
    {
        size_t my_slot = gth_thread_current_slot_index();
        if (my_slot >= GTH_MAX_THREADS)
        {
            return GTH_ESTATE;
        }

        gth_wq_enqueue(&impl->wq, my_slot);
        gth_trace_sem_wait(gth_thread_self(), (const void *)s, 0U);
        gth_thread_block_reason(GTH_BLOCK_REASON_SEM);

        gth_thread_record_t *current = &gth_runtime_state()->threads[my_slot];
        if (current->handoff_kind == GTH_HANDOFF_SEM && current->handoff_sync == (void *)s)
        {
            current->handoff_kind = GTH_HANDOFF_NONE;
            current->handoff_sync = NULL;
            if (impl->pending_handoffs > 0U)
            {
                impl->pending_handoffs -= 1U;
            }
        }
    }
    else
    {
        impl->count -= 1U;
        gth_trace_sem_wait(gth_thread_self(), (const void *)s, impl->count + 1U);
    }

    return GTH_OK;
}

gth_status_t gth_sem_post(gth_sem_t *s)
{
    if (s == NULL)
    {
        return GTH_EINVAL;
    }

    gth_sem_impl_t *impl = gth_sem_impl(s);
    if (impl->initialized == 0U)
    {
        return GTH_ESTATE;
    }

    if (!gth_wq_is_empty(&impl->wq))
    {
        uint8_t waiter_slot = gth_wq_dequeue(&impl->wq);
        if (waiter_slot != GTH_WQ_NONE)
        {
            gth_thread_record_t *waiter = &gth_runtime_state()->threads[waiter_slot];
            waiter->handoff_kind = GTH_HANDOFF_SEM;
            waiter->handoff_sync = (void *)s;
            impl->pending_handoffs += 1U;
            gth_trace_sem_wake(gth_thread_self(), (const void *)s);
            gth_thread_unblock_slot((size_t)waiter_slot);
        }
    }
    else
    {
        if (impl->count == UINT32_MAX)
        {
            return GTH_EINVAL;
        }
        impl->count += 1U;
    }

    gth_trace_sem_post(gth_thread_self(), (const void *)s, impl->count);
    return GTH_OK;
}

void gth_sem_cancel_handoff(gth_sem_t *s)
{
    if (s == NULL)
    {
        return;
    }

    gth_sem_impl_t *impl = gth_sem_impl(s);
    if (impl->initialized == 0U)
    {
        return;
    }

    if (impl->pending_handoffs > 0U)
    {
        impl->pending_handoffs -= 1U;
    }

    if (!gth_wq_is_empty(&impl->wq))
    {
        uint8_t waiter_slot = gth_wq_dequeue(&impl->wq);
        if (waiter_slot != GTH_WQ_NONE)
        {
            gth_thread_record_t *waiter = &gth_runtime_state()->threads[waiter_slot];
            waiter->handoff_kind = GTH_HANDOFF_SEM;
            waiter->handoff_sync = (void *)s;
            impl->pending_handoffs += 1U;
            gth_trace_sem_wake(gth_thread_self(), (const void *)s);
            gth_thread_unblock_slot((size_t)waiter_slot);
            return;
        }
    }

    if (impl->count < UINT32_MAX)
    {
        impl->count += 1U;
    }
}

gth_status_t gth_sem_destroy(gth_sem_t *s)
{
    if (s == NULL)
    {
        return GTH_EINVAL;
    }

    const gth_sem_impl_t *impl = gth_sem_cimpl(s);
    if (impl->initialized == 0U)
    {
        return GTH_ESTATE;
    }

    if (!gth_wq_is_empty(&impl->wq) || impl->pending_handoffs != 0U)
    {
        return GTH_EBUSY;
    }

    memset(s, 0, sizeof(*s));
    return GTH_OK;
}
