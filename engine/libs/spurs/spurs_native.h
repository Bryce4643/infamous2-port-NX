/* spurs_native.h -- native (host-side) dispatch of the WWS job manager: command-stream model, probes, counters.
 *
 * WHAT THIS GAME RUNS ON THE SPUs (evidence: codex-work/2026-11-19/spurs-native/RESULT.md)
 *
 *   lifted libsre SPURS kernel (image 100, libsre_spu_20380)
 *       -> WWS job manager policy module "wwsjob_pm_at_008E5B00" (code span at LS 0xA00, 0x2E80 bytes)
 *           -> WWS job modules (jobmod_*, overlay images 200..226 in the job code buffer at LS 0x4000+)
 *
 * There are no cellSpursJobChain chains: the title builds WWS batches (8-byte command streams) in main memory;
 * the policy module claims them, fetches each command list into LS 0xC00, stages the job's buffers (DMA lists),
 * loads the job module and calls it (bisle at LS 0x3214, return 0x3218), and decrements dependencies. The PM is
 * software pipelined: the next job is staged from the interrupt handler (MFC list stall-and-notify) while the
 * current job runs, and the job itself calls back into PM code (claim / prefetch).
 *
 * This unit holds
 *   - the exact WWS command word layout, as the PM's interpreter (LS 0x1AE8, jump table at LS 0x1600) reads it;
 *   - PS3_SPURS_NATIVE_JOBS: the switch, the counters and the log lines ("[spurs-native]") that make a hardware
 *     run prove whether the native path was reached, how many jobs it covered and why anything fell back;
 *   - the marked call site for ps3_jobwait_notify().
 *
 * The executor itself (a host implementation of the PM state machine) is NOT implemented: see RESULT.md for why
 * and what it takes. Every job is therefore reported as a fallback to the emulated PM with reason "pm-emulated".
 */
#ifndef SPURS_NATIVE_H
#define SPURS_NATIVE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct spu_context;

/* ---- the switch ------------------------------------------------------------------------------------------- */
/* PS3_SPURS_NATIVE_JOBS: 0 = off (default; nothing changes, no hook costs more than one load and a branch),
 * 1 = probe + native dispatch where the executor covers the batch (today: probe only), 2 = as 1 and verify. */
int spurs_native_mode(void);

/* ---- WWS command stream ------------------------------------------------------------------------------------- */
/* One command is 8 bytes, big endian: u32 flags, u32 data. commandNum = (flags >> 9) & 7 selects the handler
 * through the table of 8 words at LS 0x1600 (the PM does `lqd 0x1600(commandNum*4)`; 7 is rejected). */
enum {
    WWS_CMD_NOP = 0, WWS_CMD_RESERVE_BUFSET = 1, WWS_CMD_USE_BUFFER = 2, WWS_CMD_UNRESERVE_BUFSETS = 3,
    WWS_CMD_REQ_DEP_DEC = 4, WWS_CMD_RUN_JOB = 5, WWS_CMD_END = 6, WWS_CMD_INVALID = 7
};
#define WWS_CMD_NUM(flags)       (((flags) >> 9) & 7u)
#define WWS_CMD_BUFSET(flags)    (((flags) >> 5) & 0xFu)    /* UseBuffer / ReserveBufSet: logical buffer set */
#define WWS_CMD_BUF(flags)       ((flags) & 0x1Fu)          /* UseBuffer: logical buffer in the set          */
#define WWS_CMD_OUT_SHARE(flags) (((flags) >> 13) & 1u)     /* "outputShareable" (SPU_CMDDUMP decode)        */
#define WWS_CMD_WRITE_IF_DISC(flags) (((flags) >> 12) & 1u)
#define WWS_CMD_LIST_HDR 12u                                /* commands fetched with a job: 96 bytes          */

/* LS addresses (fixed by the PM image, same in every recording): command buffer, handler table. */
#define WWS_LS_CMDBUF      0xC00u
#define WWS_LS_CMD_TABLE   0x1600u
#define WWS_LS_LOAD_STATE  0x12A0u   /* g_WwsJob_loadJobState: 0 none 1 readCommands 2 executeCommands 3 ...  */
#define WWS_LS_BUFSETARRAY 0xDF0u    /* g_WwsJob_bufferSetArray: 64 bytes per job slot                         */
#define WWS_LS_JOB_RET     0x3218u   /* the job manager's job return address (r0 at the bisle at 0x3214)       */

typedef struct {
    uint8_t  n[8];              /* count of each command kind (saturating), index = commandNum */
    uint8_t  n_cmds;            /* commands scanned (up to the first kRunJob, inclusive)         */
    uint8_t  has_run;
    uint8_t  shape_simple;      /* 1 = R{3,4} U{3,4} X [D] J : the one job shape every recording of the title shows */
    uint8_t  pad;
    char     shape[24];         /* e.g. "R4U4XJ" ; run-length of the kinds up to the job                       */
} wws_shape_t;

/* Scan the command words of one job (big endian, `ncmds` of them) up to and including its first kRunJob. */
void spurs_wws_shape(const uint8_t* be_cmds, uint32_t ncmds, wws_shape_t* out);

/* ---- probes called from the real dispatch path --------------------------------------------------------------- */
/* spu_jobrec_job_call: a WWS job module is about to run (the PM's bisle). `ls` is the SPU's local store. */
void spurs_native_note_job_begin(struct spu_context* ctx, int ovl, const uint8_t* ls, uint64_t t_ns);
/* ... and has returned to the PM. */
void spurs_native_note_job_end(struct spu_context* ctx, int ovl, uint64_t t_ns);

/* Counters, for tests and for the executor's own accounting. */
typedef struct {
    uint64_t jobs;                                   /* job windows seen */
    uint64_t lists_simple, lists_consumed, lists_other;   /* next-job command lists classified at window end */
    uint64_t gaps_busy, gaps_idle;                   /* gaps between two windows of one SPU thread: <= / > 2 ms */
    uint64_t native, fallback;                       /* jobs executed natively / handed to the emulated PM */
} spurs_native_stats_t;
void spurs_native_get_stats(spurs_native_stats_t* out);

/* ---- completion words (coordinator note 2026-11-19) -------------------------------------------------------- */
/* Any host-side write of a job / batch completion word or dependency counter that does NOT go through the
 * emulated MFC PUT / atomic paths (those call PS3_JOBWAIT_HOOK themselves: spu_dma.h, spu_channels.c) must be
 * followed by SPURS_NATIVE_COMPLETION_NOTIFY(ea, size), AFTER the data is in guest memory and any lock-line stripe
 * is released: PS3_MAIN_JOBWAIT lets the main PPU thread sleep on those words and wakes it only from there.
 * This unit writes no completion word today (the executor does not exist), so the macro has no call site yet; the
 * places where the executor will have to use it are marked "COMPLETION-NOTIFY" in RESULT.md (kReqDepDec's
 * dependency decrement, the batch / ticket completion store, and the final job PUT if the executor performs it). */
#include "../../runtime/syscalls/ps3_jobwait.h"
#define SPURS_NATIVE_COMPLETION_NOTIFY(ea, size) PS3_JOBWAIT_HOOK((ea), (size))

#ifdef __cplusplus
}
#endif

#endif /* SPURS_NATIVE_H */
