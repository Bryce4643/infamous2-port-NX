/* Resumable write-protection faults (Switch 2): the hook rsx_wtrack.c's Horizon tracker would need.
 *
 * RESULT (inf2probe, 2026-12-05, four runs): it cannot work. Under kaiHEN a write to a page made read-only with
 * svcSetMemoryPermission ends the process before this entry (or any user code) runs: the kernel does not hand
 * the NRO its exceptions. Kept with the probe as a record; the game does not link it.
 *
 * libnx's exception entry (__libnx_exception_entry, libounce exception.o) is one-way: it copies the faulting
 * context into one global dump, rewrites the kernel's saved context so the thread continues in the handler on
 * the exception stack, and calls svcBreak when the handler returns. A write to a page the tracker made
 * read-only must instead come back to the very instruction that faulted. The link wraps the entry
 * (-Wl,--wrap=__libnx_exception_entry); the wrapper below takes a data abort that is a write permission fault
 * to a page hz2_fault's handler claims, and returns with svcReturnFromException(0) -- which resumes the thread
 * from the kernel's saved context (x0-x8, lr, sp, pc in the thread's exception context) with the live x9-x29 --
 * having changed nothing. Everything else goes to libnx's entry untouched (the crash screen and fault.log).
 *
 * The kernel's exception context (x1 on entry; the layout libnx's entry reads): x0..x8 at +0, lr +72, sp +80,
 * pc +88, pstate +96, afsr0 +100, afsr1 +104, esr +108, far +112. The kernel lets one thread of the process
 * be in a user exception at a time, so the handler never runs twice at once.
 *
 * The kernel enters the handler with sp inside the process-local region, just above the exception context
 * itself: libnx's entry pushes 128 bytes there, and the first build of this wrapper (a 640-byte frame there)
 * overwrote the saved context and resumed into garbage (inf2probe, 2026-12-05). The wrapper therefore moves to a
 * stack of its own at once -- one is enough, since one thread at a time is in a user exception -- using only
 * x2-x3, which the resume reloads from the context anyway. There it saves every register a C call may change
 * (x0-x1, x9-x18, fp/lr, FPSR, q0-q31), so the handler may be ordinary C, and puts sp back before leaving. */
#include <stdalign.h>
#include <stdint.h>

#include "hz2_fault.h"

static volatile hz2_fault_handler s_handler;
alignas(16) uint8_t hz2_fault_stack[0x4000];   /* the wrapper's own stack (see above) */
volatile uint64_t hz2_fault_taken, hz2_fault_passed, hz2_fault_seen, hz2_fault_last_esr, hz2_fault_last_far;

void (*volatile hz2_fault_trace)(int stage, uint64_t a, uint64_t b, uint64_t c);

void hz2_fault_set_handler(hz2_fault_handler handler) { __atomic_store_n(&s_handler, handler, __ATOMIC_SEQ_CST); }

/* 1 = handled: resume the faulting instruction. */
int hz2_fault_fast(const uint8_t *ctx, uint64_t kernel_sp, uint64_t type);
int hz2_fault_fast(const uint8_t *ctx, uint64_t kernel_sp, uint64_t type)
{
    if (!ctx) {   /* no exception context: libnx's entry gives up on these too */
        void (*const trace)(int, uint64_t, uint64_t, uint64_t) = hz2_fault_trace;
        if (trace) trace(0, type, kernel_sp, 0);
        return 0;
    }
    const uint32_t esr = *(const uint32_t *)(ctx + 108);
    const uint64_t far = *(const uint64_t *)(ctx + 112);
    const hz2_fault_handler handler = __atomic_load_n(&s_handler, __ATOMIC_ACQUIRE);
    __atomic_fetch_add(&hz2_fault_seen, 1, __ATOMIC_RELAXED);
    hz2_fault_last_esr = esr; hz2_fault_last_far = far;
    void (*const trace)(int, uint64_t, uint64_t, uint64_t) = hz2_fault_trace;
    if (trace) trace(1, esr, far, kernel_sp);
    /* EC 0x24: data abort from EL0; WnR (bit 6): a write; DFSC 0b0011xx: a permission fault (levels 0-3) */
    if (!handler || (esr >> 26) != 0x24u || !(esr & 0x40u) || (esr & 0x3Cu) != 0x0Cu) return 0;
    if (!handler(far)) { __atomic_fetch_add(&hz2_fault_passed, 1, __ATOMIC_RELAXED); return 0; }
    if (trace) trace(2, *(const uint64_t *)(ctx + 88), *(const uint64_t *)(ctx + 80), (uint64_t)(uintptr_t)ctx);
    __atomic_fetch_add(&hz2_fault_taken, 1, __ATOMIC_RELAXED);
    return 1;
}

__asm__(
    ".section .text.__wrap___libnx_exception_entry,\"ax\",%progbits\n"
    ".global __wrap___libnx_exception_entry\n"
    ".type __wrap___libnx_exception_entry, %function\n"
    ".balign 16\n"
    "__wrap___libnx_exception_entry:\n"
    "    mov   x2, sp\n"                    /* the kernel's sp: just above the exception context */
    "    adrp  x3, hz2_fault_stack + 0x4000\n"
    "    add   x3, x3, :lo12:hz2_fault_stack + 0x4000\n"
    "    mov   sp, x3\n"
    "    sub   sp, sp, #640\n"
    "    str   x2, [sp, #120]\n"
    "    stp   x0, x1, [sp, #0]\n"
    "    stp   x9, x10, [sp, #16]\n"
    "    stp   x11, x12, [sp, #32]\n"
    "    stp   x13, x14, [sp, #48]\n"
    "    stp   x15, x16, [sp, #64]\n"
    "    stp   x17, x18, [sp, #80]\n"
    "    stp   x29, x30, [sp, #96]\n"
    "    mrs   x9, fpsr\n"
    "    str   x9, [sp, #112]\n"
    "    add   x9, sp, #128\n"
    "    stp   q0, q1, [x9, #0]\n"
    "    stp   q2, q3, [x9, #32]\n"
    "    stp   q4, q5, [x9, #64]\n"
    "    stp   q6, q7, [x9, #96]\n"
    "    stp   q8, q9, [x9, #128]\n"
    "    stp   q10, q11, [x9, #160]\n"
    "    stp   q12, q13, [x9, #192]\n"
    "    stp   q14, q15, [x9, #224]\n"
    "    stp   q16, q17, [x9, #256]\n"
    "    stp   q18, q19, [x9, #288]\n"
    "    stp   q20, q21, [x9, #320]\n"
    "    stp   q22, q23, [x9, #352]\n"
    "    stp   q24, q25, [x9, #384]\n"
    "    stp   q26, q27, [x9, #416]\n"
    "    stp   q28, q29, [x9, #448]\n"
    "    stp   q30, q31, [x9, #480]\n"
    "    mov   x3, x0\n"                    /* the exception type */
    "    mov   x0, x1\n"
    "    mov   x1, x2\n"                    /* the kernel's sp, for the trace */
    "    mov   x2, x3\n"
    "    bl    hz2_fault_fast\n"
    "    mov   w2, w0\n"
    "    add   x9, sp, #128\n"
    "    ldp   q0, q1, [x9, #0]\n"
    "    ldp   q2, q3, [x9, #32]\n"
    "    ldp   q4, q5, [x9, #64]\n"
    "    ldp   q6, q7, [x9, #96]\n"
    "    ldp   q8, q9, [x9, #128]\n"
    "    ldp   q10, q11, [x9, #160]\n"
    "    ldp   q12, q13, [x9, #192]\n"
    "    ldp   q14, q15, [x9, #224]\n"
    "    ldp   q16, q17, [x9, #256]\n"
    "    ldp   q18, q19, [x9, #288]\n"
    "    ldp   q20, q21, [x9, #320]\n"
    "    ldp   q22, q23, [x9, #352]\n"
    "    ldp   q24, q25, [x9, #384]\n"
    "    ldp   q26, q27, [x9, #416]\n"
    "    ldp   q28, q29, [x9, #448]\n"
    "    ldp   q30, q31, [x9, #480]\n"
    "    ldr   x9, [sp, #112]\n"
    "    msr   fpsr, x9\n"
    "    ldp   x0, x1, [sp, #0]\n"
    "    ldp   x9, x10, [sp, #16]\n"
    "    ldp   x11, x12, [sp, #32]\n"
    "    ldp   x13, x14, [sp, #48]\n"
    "    ldp   x15, x16, [sp, #64]\n"
    "    ldp   x17, x18, [sp, #80]\n"
    "    ldp   x29, x30, [sp, #96]\n"
    "    ldr   x3, [sp, #120]\n"
    "    mov   sp, x3\n"
    "    cbz   w2, 2f\n"
    "    mov   w0, wzr\n"
    "    svc   0x28\n"                      /* svcReturnFromException(0): back to the faulting instruction */
    "1:  b     1b\n"
    "2:  b     __real___libnx_exception_entry\n"
    ".size __wrap___libnx_exception_entry, .-__wrap___libnx_exception_entry\n"
    ".text\n");
