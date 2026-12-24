#ifndef GTHREADS_INTERNAL_WAIT_QUEUE_H
#define GTHREADS_INTERNAL_WAIT_QUEUE_H

#include <stdint.h>

#define GTH_WQ_NONE 0xFFU

/*
 * Intrusive FIFO wait queue over thread slot indices (0..GTH_MAX_THREADS-1).
 * Linkage (wait_prev, wait_next, wait_queue) lives on gth_thread_record_t so
 * capacity scales with GTH_MAX_THREADS and cancellation unlinks in O(1).
 */
typedef struct
{
    uint8_t head;
    uint8_t tail;
    uint8_t count;
} gth_wait_queue_t;

static inline void gth_wq_init(gth_wait_queue_t *wq)
{
    wq->head = GTH_WQ_NONE;
    wq->tail = GTH_WQ_NONE;
    wq->count = 0U;
}

static inline int gth_wq_is_empty(const gth_wait_queue_t *wq)
{
    return wq->count == 0U;
}

#endif
