# gthreads

[![Build & Test](https://github.com/k5602/gthreads/actions/workflows/ci.yml/badge.svg)](https://github.com/k5602/gthreads/actions/workflows/ci.yml)
![Language](https://img.shields.io/badge/language-C17%20%2F%20x86__64%20ASM-blue.svg)
![Sanitizers](https://img.shields.io/badge/sanitizers-ASan%20%2F%20UBSan-green.svg)

A deterministic user-space threading runtime in C17 & x86_64 assembly for Linux.

![gthreads demo](docs/assets/demo.gif)

## Why I Built This

After building Vulnera and winning Huawei Spark Infinity, I wanted to go back deeper into systems engineering, Linux OS internals, and low-level concurrency primitives.

This has been my longest project to MVP working from February to July learning and building every layer from scratch: x86-64 assembly context switching, stack guard management, custom schedulers, and synchronization queues.

My planned next step is to build custom concurrency primitives on top of this runtime.

If you have any guidance, notes, ideas, or feedback, it would be greatly appreciated as this is a work in progress and it's educational project.

---

## Architecture

```mermaid
flowchart TD
    subgraph UserSpace["User Space Application"]
        APP["Green Thread Logic"]
    end

    subgraph API["Public API Layer (gthreads.h)"]
        TC["gth_thread_create()"]
        YIELD["gth_thread_yield()"]
        SYNC["gth_mutex_lock / gth_sem_wait"]
    end

    subgraph Core["Runtime & Scheduler Engine"]
        SCHED["Scheduler Loop (Circular RR / Priority)"]
        WQ["Intrusive Wait Queues"]
        TRACE["Trace & Replay Engine"]
    end

    subgraph Context["Low-Level Context & Stack Subsystem"]
        ASM["gth_ctx_swap (x86_64 Assembly)"]
        STACK["Stack Allocator (mmap + mprotect Guard)"]
    end

    APP --> API
    TC --> SCHED
    YIELD --> ASM
    SYNC --> WQ
    WQ --> SCHED
    SCHED --> ASM
    ASM --> STACK
```

---

## Technical Highlights

- **Zero Dependencies & Assembly Context Switch**: Hand-written x86-64 assembly (`src/context/ctx_x86_64.S`) preserving System V AMD64 ABI callee-saved GP registers plus MXCSR and x87 FCW in a 72-byte `gth_ctx_t` (valid for cooperative switching; signal-based preemption would require full XSAVE/FXSAVE). Includes ASan fiber-switch hooks in Debug builds and `mmap` stacks with `mprotect` guard pages.
- **Deterministic Replay & Fuzzing**: Binary event recorder (`GTR2` format) and replay engine with divergence detection. Schedule fuzzing uses Vigna xorshift128+ seeded with SplitMix64, enabled via `gth_runtime_config_t.enable_schedule_fuzzing`.
- **Fair Schedulers & Sync Primitives**: Circular Round-Robin and Priority schedulers (with round-robin tie-breaking for equal priorities). Mutexes, counting semaphores, condition variables, and green-thread `join` share O(1) intrusive doubly-linked wait queues with O(1) unlink on `gth_thread_cancel()`.
- **Empirical Performance**: Verified clean under AddressSanitizer and UndefinedBehaviorSanitizer (GCC 14 Release benchmarks on Linux x86_64).

| Operation | Latency / Throughput | Notes |
|---|---|---|
| **Context switch (yield)** | ~33 ns | 100 threads, 100k yields |
| **Thread create + join** | ~8.4 µs | includes `mmap`/`mprotect`/`munmap` |
| **Mutex lock + unlock** | ~12 ns | uncontended fast path |
| **Semaphore wait + post** | ~31 ns (~32M ops/sec) | 5 producers, 1 consumer |

---

## Quick Start

```c
#include <stdio.h>
#include <gthreads/gthreads.h>

static void *worker(void *arg) {
    printf("Running on green thread %lu\n", (unsigned long)gth_thread_self());
    return arg;
}

int main(void) {
    gth_runtime_init(&(gth_runtime_config_t){
        .stack_size_bytes = 65536,
        .policy = GTH_SCHED_RR,
        .quantum_us = 1000
    });

    gth_tid_t tid;
    gth_thread_create(&tid, NULL, worker, NULL);
    gth_thread_join(tid, NULL);
    gth_runtime_shutdown();
    return 0;
}
```

---

## Build & Test

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```
Requires: Linux x86_64, CMake >= 3.20, GCC/Clang (C17), `libcmocka-dev`.

---

## Documentation

- [Architecture Design](docs/ARCHITECTURE.md) - Deep dive into stack allocation, context switching flow, ABI alignment, and internal state.
