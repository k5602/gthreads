# gthreads Architecture

A deterministic user-space threading runtime in C17 for Linux x86_64.

## Overview

gthreads implements cooperative green threads in user space. The runtime manages its own stacks, context switching, scheduling, synchronization primitives, and a trace/replay/fuzz subsystem for reproducing concurrency interleavings.

## Module Map

```
gthreads/
  include/gthreads/         Public API (gthreads.h)
  src/
    runtime/                Runtime lifecycle, global state
    context/                Context save/restore (x86_64 ASM + C/ASan wrappers)
    sched/                  Scheduler: RR and priority with RR tie-breaking
    thread/                 Thread lifecycle, intrusive wait queues, join, cancel
    sync/                   Mutex, semaphore, condition variable
    trace/                  Trace recording, binary format, replay, fuzz
    internal/               Internal headers (runtime_state.h)
  examples/                 Example programs
  benchmarks/               Microbenchmarks
  tests/                    CMocka unit tests
  docs/                     Documentation
```

## Layer Diagram

```
+------------------------------------------------------------------+
|                     Application / Examples                       |
+------------------------------------------------------------------+
|                       Public API (gthreads.h)                    |
+------------------------------------------------------------------+
|    Thread Mgmt   |  Scheduler  |   Sync Primitives  |   Trace    |
|   (thread.c)     | (scheduler) | (mutex/sem/cond.c) |  (trace/)  |
+------------------------------------------------------------------+
|              Context Switching  (context.c + ctx_x86_64.S)       |
+------------------------------------------------------------------+
|              Stack Management   (stack.c)                        |
+------------------------------------------------------------------+
|              Runtime State      (runtime.c, runtime_state.h)     |
+------------------------------------------------------------------+
|              OS: mmap, mprotect, clock_gettime                   |
+------------------------------------------------------------------+
```

Each layer depends only on the layers below it. The public API header is the only external interface; internal functions use the `gth_` prefix and live in `src/internal/runtime_state.h`.

## Core Data Structures

### gth_runtime_state_t

Single global runtime state (file-scope static in `runtime.c`). Holds all mutable state for the process.

```c
typedef struct {
    int initialized;
    gth_runtime_config_t config;
    gth_tid_t next_tid;                           // Monotonically increasing, starts at 1
    gth_tid_t current_tid;                        // TID of the running thread (0 = host)
    size_t current_slot;                          // O(1) slot index (GTH_MAX_THREADS = host)
    uint64_t context_switches;                    // Total context switches since init
    gth_ctx_t scheduler_ctx;                      // Host/scheduler context
    const void *sched_stack_bottom;               // Host stack bounds for ASan fiber hooks
    size_t sched_stack_size;
    gth_thread_record_t threads[GTH_MAX_THREADS]; // Fixed 128-slot thread table
    size_t last_rr_slot;                          // Last slot picked (shared by RR and Priority)

    gth_scheduler_mode_t mode;                    // NORMAL | RECORD | REPLAY | FUZZ
    gth_trace_state_t *trace;
    gth_replay_state_t *replay;
    gth_fuzz_state_t *fuzz;
} gth_runtime_state_t;
```

### gth_thread_record_t

One slot per thread in a fixed 128-slot table (`GTH_MAX_THREADS`). Each slot carries intrusive wait-queue links and a `join_wq` for green threads blocked in `gth_thread_join()`.

```c
typedef struct {
    gth_tid_t tid;
    gth_thread_fn fn;
    void *arg;
    void *retval;
    uint32_t priority;
    gth_thread_state_t state;      // EMPTY|READY|RUNNING|BLOCKED|DONE|CANCELED
    gth_ctx_t ctx;                 // 72-byte saved register + FP control context
    gth_stack_allocation_t stack;  // Guard-page protected stack
    size_t slot_index;
    uint8_t wait_prev;             // Intrusive wait-queue prev link (0xFF = none)
    uint8_t wait_next;             // Intrusive wait-queue next link (0xFF = none)
    gth_wait_queue_t *wait_queue;  // Queue this thread is blocked on, or NULL
    gth_wait_queue_t join_wq;      // Green threads blocked joining this thread
} gth_thread_record_t;
```

### gth_ctx_t

72-byte register save area for cooperative switching on Linux x86_64.

Under the System V AMD64 ABI, XMM/YMM/ZMM and x87 data registers are caller-saved. Because switching is cooperative (triggered through a normal C call), the compiler spills any live vector registers before calling `gth_ctx_swap()`. Only callee-saved GP registers (`RBX`, `RBP`, `R12`-`R15`, `RSP`, `RIP`) plus `MXCSR` (4 bytes) and the x87 FPU control word `FCW` (2 bytes) need to be saved.

Trade-off: this avoids a 16 KiB per-thread XSAVE buffer and cuts switch latency to ~33 ns, but it only holds for cooperative switching. Adding asynchronous signal-based preemption later would require full XSAVE/FXSAVE state save on signal entry.

```c
typedef struct {
    void *regs[8];  // [0]=RBX [1]=RBP [2]=R12 [3]=R13
                    // [4]=R14 [5]=R15 [6]=RSP [7]=RIP
    uint32_t mxcsr; // SSE control/status register
    uint16_t fcw;   // x87 FPU control word
    uint16_t _pad;
} gth_ctx_t;
```

## Context Switching Flow & ABI Compliance

1. **Yield/block**: Thread calls `gth_thread_yield()` or blocks on a sync primitive or `gth_thread_join()`.
2. **State save**: `gth_context_switch_to_scheduler()` wraps `gth_ctx_swap(&current->ctx, &scheduler_ctx)` (with `__sanitizer_start_switch_fiber` / `__sanitizer_finish_switch_fiber` when ASan is enabled).
3. **Scheduler picks next**: `gth_scheduler_pick_ready_thread_mode()` selects the next `READY` thread.
4. **State restore**: `gth_context_switch_to_thread()` swaps from `scheduler_ctx` to `next->ctx`.
5. **Thread exit**: `gth_context_thread_trampoline()` wakes `join_wq` waiters and calls `gth_context_switch_to_scheduler(state, NULL)`. Passing `from == NULL` skips saving the dying thread's registers and destroys its ASan fake stack without allocating a dummy context on the thread stack.

First-time entry uses `gth_ctx_make()` in `src/context/ctx_x86_64.S`. `RSP` starts at `stack_top - 16` (16-byte aligned), storing the C trampoline pointer and 64-bit `slot_index` on the new stack, and seeding `MXCSR` and `FCW` from the creator.

## Thread Lifecycle

```
EMPTY -> READY -> RUNNING -> DONE
                   |    ^
                   v    |
                 BLOCKED-+
                   |
                  CANCELED
```

- **EMPTY**: Slot is free.
- **READY**: Eligible to run.
- **RUNNING**: Currently executing.
- **BLOCKED**: Linked into a mutex, semaphore, condvar, or join wait queue.
- **DONE**: Entry function returned; `retval` stored until joined once.
- **CANCELED**: Unlinked from any wait queue; `join_wq` waiters woken; self-cancel exits immediately to the scheduler.

## Scheduler Modes

| Mode | Description |
|------|-------------|
| **NORMAL** | Round-Robin or Priority (with round-robin tie-breaking among equal priorities). |
| **RECORD** | Normal scheduling while writing events to a `GTR2` trace file. |
| **REPLAY** | Context-switch decisions driven by a recorded trace file. |
| **FUZZ** | Perturbs scheduling decisions with a deterministic PRNG (`enable_schedule_fuzzing = 1`). |

## Synchronization Primitives & Intrusive Wait Queues

All sync objects (`gth_mutex_t`, `gth_sem_t`, `gth_cond_t`) store their state inline in opaque structs with no heap allocation. Wait queues are 3-byte intrusive doubly-linked FIFO heads (`head`, `tail`, `count`) over thread slot indices, with `wait_prev`/`wait_next`/`wait_queue` stored on `gth_thread_record_t`.

Because a thread can block on at most one wait queue at a time, this gives:
- Full capacity up to `GTH_MAX_THREADS` (128) with no fixed per-primitive array cap.
- O(1) enqueue, O(1) FIFO dequeue, and O(1) unlink on `gth_thread_cancel()`.

| Primitive | Operations | Semantics |
|-----------|------------|-----------|
| **Mutex** | init, lock, trylock, unlock, destroy | Non-recursive (self-relock returns `GTH_EBUSY`). Strict owner check on unlock, including host `main()` (TID 0). |
| **Semaphore** | init, wait, post, destroy | FIFO wakeup, `UINT32_MAX` overflow check, cancel unlinks waiter so `post` never drops a token. |
| **Condition Variable** | init, wait, signal, broadcast, destroy | Releases mutex before blocking, re-acquires on wakeup. |
| **Join** | `gth_thread_join()` | Host (`current_tid == 0`) drives the scheduler; green threads block on `target->join_wq`. |

## Trace / Replay / Fuzz System

### Trace Recording (`GTR2`)

`gth_trace_start()` switches the scheduler to `GTH_MODE_RECORD` and buffers 32-byte records (256 per flush) with FNV-1a checksums behind a 32-byte header. `gth_trace_stop()` flushes, closes the file, and returns to `GTH_MODE_NORMAL`.

### Deterministic Replay

`gth_replay_from()` validates the header, rejects trailing partial record bytes, verifies every record checksum, and switches to `GTH_MODE_REPLAY`. If a recorded `CONTEXT_SWITCH` targets a thread that is missing or not runnable, replay marks `diverged = 1` (inspectable via `gth_replay_get_stats()`).

### Schedule Fuzzing

Enabled by setting `config.enable_schedule_fuzzing = 1` (with optional `config.replay_seed`) before `gth_runtime_init()`. Uses Vigna xorshift128+ seeded with SplitMix64, unbiased rejection sampling for both the perturbation roll and alternative-thread selection, and a 5-decision warmup window.

## Memory Management

- **Thread stacks**: `mmap` + 1 `PROT_NONE` guard page (`mprotect`), cached `sysconf(_SC_PAGESIZE)`. Stack size validated in `[16 KiB, 64 MiB]` at `gth_runtime_init()`.
- **Thread table**: Fixed 128-slot static array (`~18 KiB` total BSS).
- **Sync objects**: Inline opaque storage, zero heap allocations.
- **Trace/replay/fuzz state**: Heap-allocated only while active and freed on stop or `gth_runtime_shutdown()`.

## Build & Test

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

Debug builds enable ASan and UBSan by default (`-DGTHREADS_ENABLE_SANITIZERS=OFF` to disable). Formatting is checked with `cmake --build build --target format-check`.
