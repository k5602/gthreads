#include <stddef.h>
#include <stdint.h>

#include "runtime_state.h"

#if defined(__SANITIZE_ADDRESS__)
#define GTH_ASAN_ENABLED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define GTH_ASAN_ENABLED 1
#endif
#endif

#ifdef GTH_ASAN_ENABLED
void __sanitizer_start_switch_fiber(void **fake_stack_save, const void *bottom, size_t size);
void __sanitizer_finish_switch_fiber(void *fake_stack_save, const void **bottom_old,
                                     size_t *size_old);
#endif

gth_status_t gth_context_init_thread(gth_ctx_t *ctx, const gth_stack_allocation_t *stack,
                                     size_t slot_index)
{
    if (ctx == NULL || stack == NULL)
    {
        return GTH_EINVAL;
    }

    /* stack_top is page-aligned; gth_ctx_make subtracts 16 keeping 16-byte alignment. */
    gth_ctx_make(ctx, stack->stack_top, gth_context_thread_trampoline, slot_index);
    return GTH_OK;
}

void gth_context_switch_to_thread(gth_runtime_state_t *state, gth_thread_record_t *thread)
{
#ifdef GTH_ASAN_ENABLED
    void *fake_stack = NULL;
    const void *stack_bottom =
        (const void *)((uintptr_t)thread->stack.stack_top - thread->stack.stack_size);
    __sanitizer_start_switch_fiber(&fake_stack, stack_bottom, thread->stack.stack_size);
    gth_ctx_swap(&state->scheduler_ctx, &thread->ctx);
    __sanitizer_finish_switch_fiber(fake_stack, NULL, NULL);
#else
    gth_ctx_swap(&state->scheduler_ctx, &thread->ctx);
#endif
}

void gth_context_switch_to_scheduler(gth_runtime_state_t *state, gth_ctx_t *from_ctx)
{
#ifdef GTH_ASAN_ENABLED
    void *fake_stack = NULL;
    __sanitizer_start_switch_fiber(from_ctx != NULL ? &fake_stack : NULL, state->sched_stack_bottom,
                                   state->sched_stack_size);
    gth_ctx_swap(from_ctx, &state->scheduler_ctx);
    __sanitizer_finish_switch_fiber(fake_stack, NULL, NULL);
#else
    gth_ctx_swap(from_ctx, &state->scheduler_ctx);
#endif
}

void gth_context_thread_trampoline(size_t slot_index_arg)
{
    gth_runtime_state_t *state = gth_runtime_state();
#ifdef GTH_ASAN_ENABLED
    __sanitizer_finish_switch_fiber(NULL, &state->sched_stack_bottom, &state->sched_stack_size);
#endif

    gth_thread_record_t *thread = &state->threads[slot_index_arg];
    void *result = thread->fn(thread->arg);

    if (thread->state != GTH_THREAD_CANCELED)
    {
        thread->retval = result;
        thread->state = GTH_THREAD_DONE;
    }
    else
    {
        thread->retval = NULL;
    }

    gth_trace_thread_exit(thread->tid, thread->retval);
    gth_thread_wake_joiners(state, thread);

    state->current_tid = 0U;
    state->current_slot = GTH_MAX_THREADS;

    /* Discard exiting thread context (from_ctx = NULL skips saving and destroys ASan fake stack).
     */
    gth_context_switch_to_scheduler(state, NULL);
}
