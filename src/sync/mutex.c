#include <stddef.h>
#include <string.h>

#include "gthreads/gthreads.h"
#include "runtime_state.h"
#include "wait_queue.h"

typedef struct
{
    uint32_t initialized;
    uint32_t locked;
    gth_tid_t owner;
    gth_wait_queue_t wq;
} gth_mutex_impl_t;

_Static_assert(sizeof(gth_mutex_impl_t) <= sizeof(gth_mutex_t),
               "mutex impl must fit in opaque storage");

static gth_mutex_impl_t *gth_mutex_impl(gth_mutex_t *m)
{
    return (gth_mutex_impl_t *)m;
}

static const gth_mutex_impl_t *gth_mutex_cimpl(const gth_mutex_t *m)
{
    return (const gth_mutex_impl_t *)m;
}

gth_status_t gth_mutex_init(gth_mutex_t *m)
{
    if (m == NULL)
    {
        return GTH_EINVAL;
    }

    memset(m, 0, sizeof(*m));
    gth_mutex_impl_t *impl = gth_mutex_impl(m);
    impl->initialized = 1U;
    impl->locked = 0U;
    impl->owner = 0U;
    gth_wq_init(&impl->wq);
    return GTH_OK;
}

gth_status_t gth_mutex_lock(gth_mutex_t *m)
{
    if (m == NULL)
    {
        return GTH_EINVAL;
    }

    gth_mutex_impl_t *impl = gth_mutex_impl(m);
    if (impl->initialized == 0U)
    {
        return GTH_ESTATE;
    }

    gth_tid_t self = gth_thread_self();

    if (impl->locked != 0U)
    {
        if (impl->owner == self)
        {
            return GTH_EBUSY;
        }

        size_t my_slot = gth_thread_current_slot_index();
        if (my_slot >= GTH_MAX_THREADS)
        {
            return GTH_ESTATE;
        }

        while (impl->locked != 0U && impl->owner != self)
        {
            gth_wq_enqueue(&impl->wq, my_slot);
            gth_trace_mutex_wait(self, (const void *)m);
            gth_thread_block_reason(GTH_BLOCK_REASON_MUTEX);
        }

        gth_thread_record_t *current = &gth_runtime_state()->threads[my_slot];
        current->handoff_kind = GTH_HANDOFF_NONE;
        current->handoff_sync = NULL;
    }

    impl->locked = 1U;
    impl->owner = self;
    gth_trace_mutex_lock(self, (const void *)m);
    return GTH_OK;
}

gth_status_t gth_mutex_trylock(gth_mutex_t *m)
{
    if (m == NULL)
    {
        return GTH_EINVAL;
    }

    gth_mutex_impl_t *impl = gth_mutex_impl(m);
    if (impl->initialized == 0U)
    {
        return GTH_ESTATE;
    }

    if (impl->locked != 0U)
    {
        return GTH_EBUSY;
    }

    impl->locked = 1U;
    impl->owner = gth_thread_self();
    return GTH_OK;
}

gth_status_t gth_mutex_unlock(gth_mutex_t *m)
{
    if (m == NULL)
    {
        return GTH_EINVAL;
    }

    gth_mutex_impl_t *impl = gth_mutex_impl(m);
    if (impl->initialized == 0U || impl->locked == 0U)
    {
        return GTH_ESTATE;
    }

    gth_tid_t self = gth_thread_self();
    if (impl->owner != self)
    {
        return GTH_ESTATE;
    }

    if (!gth_wq_is_empty(&impl->wq))
    {
        uint8_t waiter_slot = gth_wq_dequeue(&impl->wq);
        if (waiter_slot != GTH_WQ_NONE)
        {
            /* Transfer ownership directly so destroy rejects EBUSY and cancel can forward it. */
            gth_thread_record_t *waiter = &gth_runtime_state()->threads[waiter_slot];
            impl->locked = 1U;
            impl->owner = waiter->tid;
            waiter->handoff_kind = GTH_HANDOFF_MUTEX;
            waiter->handoff_sync = (void *)m;
            gth_trace_mutex_wake(self, (const void *)m);
            gth_thread_unblock_slot((size_t)waiter_slot);
        }
        else
        {
            impl->locked = 0U;
            impl->owner = 0U;
        }
    }
    else
    {
        impl->locked = 0U;
        impl->owner = 0U;
    }

    gth_trace_mutex_unlock(self, (const void *)m);
    return GTH_OK;
}

void gth_mutex_cancel_handoff(gth_mutex_t *m, gth_tid_t canceled_tid)
{
    if (m == NULL)
    {
        return;
    }

    gth_mutex_impl_t *impl = gth_mutex_impl(m);
    if (impl->initialized == 0U || impl->locked == 0U || impl->owner != canceled_tid)
    {
        return;
    }

    if (!gth_wq_is_empty(&impl->wq))
    {
        uint8_t waiter_slot = gth_wq_dequeue(&impl->wq);
        if (waiter_slot != GTH_WQ_NONE)
        {
            gth_thread_record_t *waiter = &gth_runtime_state()->threads[waiter_slot];
            impl->owner = waiter->tid;
            waiter->handoff_kind = GTH_HANDOFF_MUTEX;
            waiter->handoff_sync = (void *)m;
            gth_trace_mutex_wake(canceled_tid, (const void *)m);
            gth_thread_unblock_slot((size_t)waiter_slot);
            return;
        }
    }

    impl->locked = 0U;
    impl->owner = 0U;
}

gth_status_t gth_mutex_destroy(gth_mutex_t *m)
{
    if (m == NULL)
    {
        return GTH_EINVAL;
    }

    const gth_mutex_impl_t *impl = gth_mutex_cimpl(m);
    if (impl->initialized == 0U)
    {
        return GTH_ESTATE;
    }

    if (impl->locked != 0U || !gth_wq_is_empty(&impl->wq))
    {
        return GTH_EBUSY;
    }

    memset(m, 0, sizeof(*m));
    return GTH_OK;
}
