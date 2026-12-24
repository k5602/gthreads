#ifndef GTHREADS_INTERNAL_RUNTIME_STATE_H
#define GTHREADS_INTERNAL_RUNTIME_STATE_H

#include "../context/ctx.h"
#include "../sync/wait_queue.h"
#include "../trace/trace_format.h"
#include "gthreads/gthreads.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define GTH_MAX_THREADS 128U
#define GTH_MIN_STACK_SIZE (16U * 1024U)
#define GTH_MAX_STACK_SIZE (64U * 1024U * 1024U)
#define GTH_STACK_GUARD_PAGES 1U

    typedef enum
    {
        GTH_THREAD_EMPTY = 0,
        GTH_THREAD_READY,
        GTH_THREAD_RUNNING,
        GTH_THREAD_BLOCKED,
        GTH_THREAD_DONE,
        GTH_THREAD_CANCELED
    } gth_thread_state_t;

    typedef struct
    {
        void *memory;
        size_t total_size;
        size_t stack_size;
        void *stack_top;
        void *guard_page;
    } gth_stack_allocation_t;

    typedef enum
    {
        GTH_HANDOFF_NONE = 0,
        GTH_HANDOFF_MUTEX,
        GTH_HANDOFF_SEM
    } gth_handoff_kind_t;

    typedef struct
    {
        gth_tid_t tid;
        gth_thread_fn fn;
        void *arg;
        void *retval;
        uint32_t priority;
        gth_thread_state_t state;
        gth_ctx_t ctx;
        gth_stack_allocation_t stack;
        size_t slot_index;
        /* Intrusive wait-queue linkage (valid when wait_queue != NULL). */
        uint8_t wait_prev;
        uint8_t wait_next;
        gth_wait_queue_t *wait_queue;
        /* Pending wake handoff when woken from mutex/sem but not yet resumed. */
        gth_handoff_kind_t handoff_kind;
        void *handoff_sync;
        /* Green threads blocked in gth_thread_join() for this thread. */
        gth_wait_queue_t join_wq;
    } gth_thread_record_t;

    typedef enum
    {
        GTH_MODE_NORMAL = 0,
        GTH_MODE_RECORD = 1,
        GTH_MODE_REPLAY = 2,
        GTH_MODE_FUZZ = 3
    } gth_scheduler_mode_t;

    typedef struct
    {
        uint8_t *buffer;
        size_t capacity;
        size_t count;
        size_t record_size;
    } gth_trace_buffer_t;

    typedef struct
    {
        FILE *file;
        gth_trace_buffer_t *buffer;
        uint64_t event_count;
        uint64_t timestamp_freq;
        uint64_t start_time;
        int active;
    } gth_trace_state_t;

    typedef struct
    {
        uint8_t *events;
        size_t event_count;
        size_t current_idx;
        int diverged;
        uint64_t last_timestamp;
    } gth_replay_state_t;

    typedef struct
    {
        uint64_t state[2];
        uint64_t seed;
        uint64_t decision_count;
        uint32_t perturbation_rate;
    } gth_fuzz_state_t;

    typedef struct
    {
        int initialized;
        gth_runtime_config_t config;
        gth_tid_t next_tid;
        gth_tid_t current_tid;
        size_t current_slot;
        uint64_t context_switches;
        gth_ctx_t scheduler_ctx;
        const void *sched_stack_bottom;
        size_t sched_stack_size;
        gth_thread_record_t threads[GTH_MAX_THREADS];
        size_t last_rr_slot;

        gth_scheduler_mode_t mode;
        gth_trace_state_t *trace;
        gth_replay_state_t *replay;
        gth_fuzz_state_t *fuzz;
    } gth_runtime_state_t;

    typedef struct
    {
        uint64_t total;
        uint64_t runnable;
        uint64_t blocked;
        uint64_t finished;
    } gth_runtime_stats_snapshot_t;

    /* Core runtime state */
    gth_runtime_state_t *gth_runtime_state(void);
    gth_thread_record_t *gth_runtime_find_thread(gth_runtime_state_t *state, gth_tid_t tid);
    gth_thread_record_t *gth_runtime_alloc_thread_slot(gth_runtime_state_t *state);
    int gth_thread_is_terminal(gth_thread_state_t state);
    void gth_runtime_snapshot_stats(gth_runtime_stats_snapshot_t *snapshot);

    /* Scheduler */
    gth_status_t gth_scheduler_run_next(void);
    gth_status_t gth_scheduler_run_until(gth_tid_t tid);
    gth_status_t gth_scheduler_set_mode(gth_scheduler_mode_t mode);
    gth_thread_record_t *gth_scheduler_pick_ready_thread_mode(gth_runtime_state_t *state);

    /* Stack management */
    gth_status_t gth_stack_allocate(size_t stack_size_bytes, gth_stack_allocation_t *out_stack);
    void gth_stack_free(gth_stack_allocation_t *stack);

    /* Context switching */
    gth_status_t gth_context_init_thread(gth_ctx_t *ctx, const gth_stack_allocation_t *stack,
                                         size_t slot_index);
    void gth_context_switch_to_thread(gth_runtime_state_t *state, gth_thread_record_t *thread);
    void gth_context_switch_to_scheduler(gth_runtime_state_t *state, gth_ctx_t *from_ctx);
    void gth_context_thread_trampoline(size_t slot_index_arg);

    /* Thread lifecycle & intrusive wait queue operations */
    gth_status_t gth_thread_block(void);
    gth_status_t gth_thread_block_reason(gth_block_reason_t reason);
    gth_status_t gth_thread_unblock_slot(size_t slot_index);
    void gth_thread_wake_joiners(gth_runtime_state_t *state, gth_thread_record_t *thread);
    size_t gth_thread_current_slot_index(void);
    void gth_wq_enqueue(gth_wait_queue_t *wq, size_t slot_index);
    uint8_t gth_wq_dequeue(gth_wait_queue_t *wq);
    int gth_wq_remove(gth_wait_queue_t *wq, size_t slot_index);
    void gth_mutex_cancel_handoff(gth_mutex_t *m, gth_tid_t canceled_tid);
    void gth_sem_cancel_handoff(gth_sem_t *s);

    /* Trace system */
    gth_status_t gth_trace_init(void);
    void gth_trace_cleanup(void);
    void gth_trace_record(uint8_t type, gth_tid_t tid, uint64_t data1, uint64_t data2);
    void gth_trace_flush(void);
    int gth_trace_is_active(void);

    void gth_trace_context_switch(gth_tid_t from_tid, gth_tid_t to_tid);
    void gth_trace_thread_create(gth_tid_t tid);
    void gth_trace_thread_exit(gth_tid_t tid, void *retval);
    void gth_trace_thread_cancel(gth_tid_t target_tid);
    void gth_trace_thread_block(gth_tid_t tid, gth_block_reason_t reason);
    void gth_trace_thread_unblock(gth_tid_t tid);
    void gth_trace_thread_yield(gth_tid_t tid);

    void gth_trace_mutex_lock(gth_tid_t tid, const void *mutex_addr);
    void gth_trace_mutex_unlock(gth_tid_t tid, const void *mutex_addr);
    void gth_trace_mutex_wait(gth_tid_t tid, const void *mutex_addr);
    void gth_trace_mutex_wake(gth_tid_t tid, const void *mutex_addr);

    void gth_trace_sem_wait(gth_tid_t tid, const void *sem_addr, uint32_t count_before);
    void gth_trace_sem_post(gth_tid_t tid, const void *sem_addr, uint32_t count_after);
    void gth_trace_sem_wake(gth_tid_t tid, const void *sem_addr);

    void gth_trace_cond_wait(gth_tid_t tid, const void *cond_addr);
    void gth_trace_cond_signal(gth_tid_t tid, const void *cond_addr, gth_tid_t target_tid);
    void gth_trace_cond_broadcast(gth_tid_t tid, const void *cond_addr, uint32_t wake_count);

    /* Replay system */
    gth_status_t gth_replay_init(const char *trace_path);
    void gth_replay_cleanup(void);
    int gth_replay_next_event(uint8_t *out_type, gth_tid_t *out_tid, uint64_t *out_data);
    int gth_replay_has_diverged(void);
    void gth_replay_mark_diverged(void);
    gth_thread_record_t *gth_replay_next_thread(gth_runtime_state_t *state);

    /* Fuzz system */
    gth_status_t gth_fuzz_init(uint64_t seed);
    void gth_fuzz_cleanup(void);
    int gth_fuzz_should_perturb(void);
    uint64_t gth_fuzz_random(void);
    gth_thread_record_t *gth_fuzz_pick_thread(gth_runtime_state_t *state,
                                              gth_thread_record_t *normal_choice);

#ifdef __cplusplus
}
#endif

#endif /* GTHREADS_INTERNAL_RUNTIME_STATE_H */
