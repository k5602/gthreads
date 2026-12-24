/*
 * x86_64 cooperative context switch for gthreads.
 * Preserves System V AMD64 ABI callee-saved GP registers plus MXCSR and x87 FCW.
 * endbr64 keeps indirect jumps IBT-safe; NOP elsewhere.
 */

    .text

/* ------------------------------------------------------------------ */
/* gth_ctx_swap(gth_ctx_t *from, gth_ctx_t *to)                       */
/*   from = %rdi (may be NULL on thread exit), to = %rsi              */
/* ------------------------------------------------------------------ */
    .globl  gth_ctx_swap
    .type   gth_ctx_swap, @function
gth_ctx_swap:
    endbr64
    .cfi_startproc
    .cfi_undefined %rbx
    .cfi_undefined %rbp
    .cfi_undefined %r12
    .cfi_undefined %r13
    .cfi_undefined %r14
    .cfi_undefined %r15

    testq   %rdi, %rdi
    jz      .Lrestore

    /* Save callee-saved GP registers into from->regs */
    movq    %rbx,    (%rdi)     /* regs[0] = RBX */
    movq    %rbp,   8(%rdi)     /* regs[1] = RBP */
    movq    %r12,  16(%rdi)     /* regs[2] = R12 */
    movq    %r13,  24(%rdi)     /* regs[3] = R13 */
    movq    %r14,  32(%rdi)     /* regs[4] = R14 */
    movq    %r15,  40(%rdi)     /* regs[5] = R15 */
    movq    %rsp,  48(%rdi)     /* regs[6] = RSP */

    /* Save resume address (address of label 1) as RIP */
    leaq    1f(%rip), %rax
    movq    %rax,  56(%rdi)     /* regs[7] = RIP */

    /* Save callee-saved FP control state */
    stmxcsr 64(%rdi)
    fnstcw  68(%rdi)

.Lrestore:
    /* Restore callee-saved FP control state */
    ldmxcsr 64(%rsi)
    fldcw   68(%rsi)

    /* Restore callee-saved GP registers from to->regs */
    movq     (%rsi), %rbx       /* RBX */
    movq    8(%rsi), %rbp       /* RBP */
    movq   16(%rsi), %r12       /* R12 */
    movq   24(%rsi), %r13       /* R13 */
    movq   32(%rsi), %r14       /* R14 */
    movq   40(%rsi), %r15       /* R15 */
    movq   48(%rsi), %rsp       /* RSP */

    /* Jump to restored RIP */
    jmpq   *56(%rsi)

    /* Resume point: when we are swapped back to, execution lands here */
1:
    endbr64
    ret

    .cfi_endproc
    .size   gth_ctx_swap, . - gth_ctx_swap

/* ------------------------------------------------------------------ */
/* gth_ctx_make(gth_ctx_t *ctx, void *stack_top,                      */
/*              void (*entry)(size_t), size_t slot_index)             */
/*   ctx        = %rdi                                                */
/*   stack_top  = %rsi                                                */
/*   entry      = %rdx                                                */
/*   slot_index = %rcx                                                */
/* ------------------------------------------------------------------ */
    .globl  gth_ctx_make
    .type   gth_ctx_make, @function
gth_ctx_make:
    endbr64
    .cfi_startproc

    /* Zero callee-saved GP registers [0..5] */
    xorq    %rax, %rax
    movq    %rax,    (%rdi)     /* regs[0] = RBX = 0 */
    movq    %rax,   8(%rdi)     /* regs[1] = RBP = 0 */
    movq    %rax,  16(%rdi)     /* regs[2] = R12 = 0 */
    movq    %rax,  24(%rdi)     /* regs[3] = R13 = 0 */
    movq    %rax,  32(%rdi)     /* regs[4] = R14 = 0 */
    movq    %rax,  40(%rdi)     /* regs[5] = R15 = 0 */

    /* Set RSP = stack_top - 16 (16-byte aligned, room for trampoline args) */
    leaq   -16(%rsi), %rax
    movq    %rax, 48(%rdi)      /* regs[6] = RSP */

    /* Store entry args on the stack at [RSP] and [RSP+8] */
    movq    %rdx, (%rax)        /* [RSP+0] = entry function pointer */
    movq    %rcx, 8(%rax)       /* [RSP+8] = slot_index (size_t) */

    /* Set RIP = gth_ctx_trampoline */
    leaq    gth_ctx_trampoline(%rip), %rax
    movq    %rax, 56(%rdi)      /* regs[7] = RIP = trampoline */

    /* Seed MXCSR and x87 FCW from creator so restore always has valid control words */
    stmxcsr 64(%rdi)
    fnstcw  68(%rdi)
    ret

    .cfi_endproc
    .size   gth_ctx_make, . - gth_ctx_make

/* ------------------------------------------------------------------ */
/* gth_ctx_trampoline - first-entry trampoline for new contexts       */
/* ------------------------------------------------------------------ */
    .globl  gth_ctx_trampoline
    .type   gth_ctx_trampoline, @function
gth_ctx_trampoline:
    endbr64
    movq     (%rsp), %rax       /* rax = entry function pointer */
    movq    8(%rsp), %rdi       /* rdi = slot_index (1st C arg) */
    callq   *%rax               /* call entry(slot_index) */
    ud2                         /* entry must not return; trap if it does */

    .size   gth_ctx_trampoline, . - gth_ctx_trampoline

    /* Mark stack as non-executable to avoid linker warning */
    .section .note.GNU-stack,"",@progbits
