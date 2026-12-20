#ifndef GTHREADS_CTX_H
#define GTHREADS_CTX_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /*
     * Cooperative context for x86_64 System V ABI.
     *
     * regs layout (offsets 0..56):
     *   [0] RBX  [1] RBP  [2] R12  [3] R13
     *   [4] R14  [5] R15  [6] RSP  [7] RIP
     *
     * System V AMD64 ABI marks all XMM/YMM/ZMM and x87 data registers as
     * caller-saved; only MXCSR (offset 64) and x87 FCW (offset 68) are
     * callee-saved across cooperative calls.
     */
    typedef struct
    {
        void *regs[8];
        uint32_t mxcsr;
        uint16_t fcw;
        uint16_t _pad;
    } gth_ctx_t;

    _Static_assert(sizeof(gth_ctx_t) == 72, "gth_ctx_t layout must match ctx_x86_64.S");

    /*
     * Save current context into `from` (skipped if `from` is NULL), then
     * restore from `to`. Returns when `from` is resumed.
     */
    void gth_ctx_swap(gth_ctx_t *from, gth_ctx_t *to);

    /*
     * Initialize a new context for first-time entry.
     *
     * ctx:        context to initialize
     * stack_top:  top of usable stack (16-byte aligned)
     * entry:      function to call on first entry (receives slot_index as arg)
     * slot_index: argument passed to entry function
     */
    void gth_ctx_make(gth_ctx_t *ctx, void *stack_top, void (*entry)(size_t), size_t slot_index);

#ifdef __cplusplus
}
#endif

#endif /* GTHREADS_CTX_H */
