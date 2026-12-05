/* Resumable write-protection faults (hz2_fault.c). Needs -Wl,--wrap=__libnx_exception_entry in the link. */
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Called (one fault at a time, on the faulting thread) with the address of a write that hit a read-only page.
 * Return 1 after making that page writable: the write is retried. 0: not ours (libnx's crash path). */
typedef int (*hz2_fault_handler)(uint64_t address);
void hz2_fault_set_handler(hz2_fault_handler handler);
extern volatile uint64_t hz2_fault_taken, hz2_fault_passed;
/* diagnostics: entries into the fast path, and the last ESR / fault address it saw */
extern volatile uint64_t hz2_fault_seen, hz2_fault_last_esr, hz2_fault_last_far;
/* diagnostics: called in the fast path; stage 1 (esr, far, the kernel's sp) on entry, stage 2 (pc, sp, context
 * address) once the handler took the fault */
extern void (*volatile hz2_fault_trace)(int stage, uint64_t a, uint64_t b, uint64_t c);

#ifdef __cplusplus
}
#endif
