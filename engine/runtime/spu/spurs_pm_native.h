/* spurs_pm_native.h -- native implementation of the SPURS WWS job-manager policy module's job-to-job window.
 *
 * WINDOW = from the moment a job returns to the job manager (LS 0x3218, the instruction after the `bisle` of PM function
 * 0x3148) to the next job call (the same `bisle`): the job-end trace, the wait for the job's DMA, the release of its buffer
 * sets, the completion walk of its job slot (buffer waits, the completion counter in the workload line, dependency
 * decrements), the loop head, and the start of the next job (the 0x3148 prologue). The lifted code of all of it is ~700 SPU
 * instructions and ~55 channel operations per job; this file does the same work with the register file in locals.
 *
 * PS3_SPURS_NATIVE_PM=1 turns it on (default 0). What it takes it takes exactly as the lifted code does (same channel
 * operations in the same order, same local-store stores, same registers that matter at the job call); what it does not
 * model it declines BEFORE changing anything, with a counted reason, and the lifted continuation runs. See
 * codex-work/2026-11-20/spurs-pm-native/RESULT.md. */
#ifndef SPURS_PM_NATIVE_H
#define SPURS_PM_NATIVE_H
#include "spu_context.h"
#ifdef __cplusplus
extern "C" {
#endif

/* 0 off, else on (a bit mask: 1 = on, 2 = on and every taken window is also run through the lifted code on a copy and compared:
 * the check mode, see spurs_pm_native.c). Set by the constructor of spurs_pm_native.c from PS3_SPURS_NATIVE_PM. */
extern volatile int g_spu_pmnat;

/* The window itself, in the "after the job's epilogue" convention (host_depth already decremented, the image restored): the
 * state at LS 0x3218 as the lifted caller's continuation sees it.
 * Returns 1: the window was done natively; ctx is exactly as the lifted code has it at its `bisle` (LS 0x3214): r0 = 0x3218,
 *            r5 = the job entry, the job's arguments in r2..r10 / r74..r79, ctx->pc = r5, interrupts to be enabled by the
 *            caller. The caller makes the job call.
 * Returns 0: declined, nothing was changed (the lifted continuation runs from LS 0x3218). */
int spurs_pm_native_window(spu_context* ctx, int32_t si);

/* The driver (spu_jobrec.c's job-call wrapper, after the job it called returned): runs windows and the next jobs until a window
 * is declined. Returns with the state of "the job just returned" (pc 0x3218), as if the lifted code had called every job. */
void spurs_pm_native_after_job(spu_context* ctx, int32_t si);

/* enter returns 1 and marks this thread busy, or 0 if it already is (the wrapper's own job call and the driver's job calls reach
 * the wrapper again through spu_indirect_branch: those only dispatch the job). leave clears it (also from spu_jobrec_unwound). */
int spurs_pm_native_enter(void);
void spurs_pm_native_leave(void);

/* replay: the entry registered for LS 0x3218 in a policy-module window replay (replaces the lifted continuation) */
void spurs_pm_native_replay_entry(spu_context* ctx);

#ifdef __cplusplus
}
#endif
#endif
