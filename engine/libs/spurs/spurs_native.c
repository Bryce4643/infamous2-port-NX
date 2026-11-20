/* spurs_native.c -- PS3_SPURS_NATIVE_JOBS: WWS job manager command model, probes, counters. See spurs_native.h.
 *
 * Everything here is cold unless PS3_SPURS_NATIVE_JOBS is set. The hooks live in spu_jobrec.c
 * (spu_jobrec_job_call: the one place where every WWS job window of every SPU thread passes, on hardware and in
 * the host replay) and call spurs_native_note_job_begin / _end.
 *
 * What it reports (stderr, prefix "[spurs-native]"):
 *   FIRST   one line the first time each job module (overlay image id) runs, with its command shape and the
 *           handler table the PM image carries, so a log proves the probe was reached and what it saw;
 *   MISS    one line per new (module, shape) that is not a simple shape, up to 24 lines;
 *   COUNT   every PS3_SPURS_NATIVE_SEC seconds (default 10): jobs seen, jobs covered natively (0 until the
 *           executor exists), fallbacks by reason, job windows' host time against the time between windows of
 *           the same SPU thread (the part of the thread's time that is policy module, kernel and waiting).
 */
#include "spurs_native.h"
#include "spu_context.h"
#include "spu_jobrec.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef SPURS_NATIVE_MUTANT_SHIFT   /* test-only mutation: the host test must fail when the command number is read wrongly */
#undef WWS_CMD_NUM
#define WWS_CMD_NUM(flags) (((flags) >> 8) & 7u)
#endif

#define SN_MAX_OVL  512
#define SN_SHAPES   32                      /* distinct non-simple list shapes remembered */

int spurs_native_mode(void)
{
    static _Atomic int s_mode = -1;
    int m = atomic_load_explicit(&s_mode, memory_order_relaxed);
    if (m < 0) {
        const char* e = getenv("PS3_SPURS_NATIVE_JOBS");
        m = (e && *e) ? atoi(e) : 0;
        if (m < 0) m = 0;
        if (m > 2) m = 2;
        atomic_store_explicit(&s_mode, m, memory_order_relaxed);
        if (m)
            fprintf(stderr, "[spurs-native] PS3_SPURS_NATIVE_JOBS=%d: probe active. The native WWS executor is "
                            "NOT implemented in this build: every job is a fallback to the emulated job manager "
                            "(reason pm-emulated); nothing is skipped.\n", m);
    }
    return m;
}

/* ---- command shapes ------------------------------------------------------------------------------------- */
static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

void spurs_wws_shape(const uint8_t* be_cmds, uint32_t ncmds, wws_shape_t* out)
{
    static const char K[8] = { 'n', 'R', 'U', 'X', 'D', 'J', 'E', '?' };   /* kinds, in commandNum order */
    memset(out, 0, sizeof *out);
    int last = -1, run = 0, len = 0;
    for (uint32_t i = 0; i < ncmds; i++) {
        const unsigned cn = WWS_CMD_NUM(be32(be_cmds + 8u * i));
        if (out->n[cn] != 255) out->n[cn]++;
        out->n_cmds++;
        if ((int)cn == last) run++;
        else {
            if (last >= 0 && len < (int)sizeof out->shape - 3) {
                out->shape[len++] = K[last];
                if (run > 1) out->shape[len++] = (char)('0' + (run > 9 ? 9 : run));
            }
            last = (int)cn; run = 1;
        }
        if (cn == WWS_CMD_RUN_JOB) { out->has_run = 1; break; }
    }
    if (last >= 0 && len < (int)sizeof out->shape - 3) {
        out->shape[len++] = K[last];
        if (run > 1) out->shape[len++] = (char)('0' + (run > 9 ? 9 : run));
    }
    out->shape[len] = 0;
    /* every list in 6,000 recordings is one of these four (see RESULT.md); anything else is a MISS */
    static const char* const simple[] = { "R3U3XJ", "R3U3XDJ", "R4U4XJ", "R4U4XDJ" };
    out->shape_simple = 0;
    for (unsigned i = 0; i < sizeof simple / sizeof *simple; i++)
        if (!strcmp(out->shape, simple[i])) out->shape_simple = 1;
}

/* ---- counters -------------------------------------------------------------------------------------------- */
typedef struct {
    _Atomic uint64_t jobs;
    _Atomic uint64_t job_ns;
    _Atomic int seen_first;
} sn_ovl;

static sn_ovl           s_ovl[SN_MAX_OVL];
static char             s_shapes[SN_SHAPES][24];     /* distinct non-simple list shapes seen (MISS lines) */
static int              s_nshapes;       /* under the lock in sn_note_list */
static _Atomic uint64_t s_lists_simple, s_lists_consumed, s_lists_other;
static _Atomic uint64_t s_gap_ns, s_gap_n, s_idle_n, s_bad_ovl, s_bad_table;
static _Atomic int      s_miss_lines, s_table_logged;
static _Atomic uint64_t s_last_print_ns, s_t0_ns;

static SPU_THREAD_LOCAL struct { uint64_t t_begin, t_end; } t_sn;

static void sn_log_table(const uint8_t* ls)
{
    int expect = 0;
    if (atomic_compare_exchange_strong(&s_table_logged, &expect, 1)) {
        fprintf(stderr, "[spurs-native] FIRST PM command handler table at LS 0x%X (commandNum -> handler):",
                WWS_LS_CMD_TABLE);
        static const char* const N[8] = { "nop", "reserveBufSet", "useBuffer", "unreserveBufSets", "reqDepDec",
                                          "runJob", "end", "invalid" };
        for (unsigned i = 0; i < 8; i++)
            fprintf(stderr, " %s=0x%X", N[i], be32(ls + WWS_LS_CMD_TABLE + 4u * i) & 0x3FFFFu);
        fprintf(stderr, "\n");
    }
}

static void sn_print(uint64_t now_ns)
{
    uint64_t jobs = 0, jns = 0;
    for (int i = 0; i < SN_MAX_OVL; i++) { jobs += atomic_load(&s_ovl[i].jobs); jns += atomic_load(&s_ovl[i].job_ns); }
    const uint64_t gn = atomic_load(&s_gap_n), gns = atomic_load(&s_gap_ns);
    fprintf(stderr, "[spurs-native] COUNT t=%.0fs jobs %llu | native 0 | fallback %llu (pm-emulated %llu, "
                    "bad-ovl %llu, bad-table %llu) | next-job lists: simple (R3|4 U3|4 X [D] J) %llu, consumed %llu, other %llu | "
                    "job windows %.0f ms, between-window gaps %.0f ms over %llu busy gaps (mean %.1f us) + %llu idle gaps\n",
            (now_ns - atomic_load(&s_t0_ns)) / 1e9, (unsigned long long)jobs, (unsigned long long)jobs,
            (unsigned long long)jobs, (unsigned long long)atomic_load(&s_bad_ovl),
            (unsigned long long)atomic_load(&s_bad_table), (unsigned long long)atomic_load(&s_lists_simple),
            (unsigned long long)atomic_load(&s_lists_consumed), (unsigned long long)atomic_load(&s_lists_other),
            jns / 1e6, gns / 1e6, (unsigned long long)gn, gn ? gns / 1e3 / (double)gn : 0.0,
            (unsigned long long)atomic_load(&s_idle_n));
    fprintf(stderr, "[spurs-native] COUNT per module (ovl:jobs/mean_us):");
    for (int i = 0; i < SN_MAX_OVL; i++) {
        const uint64_t j = atomic_load(&s_ovl[i].jobs);
        if (j) fprintf(stderr, " %d:%llu/%.0f", i, (unsigned long long)j, atomic_load(&s_ovl[i].job_ns) / 1e3 / (double)j);
    }
    fprintf(stderr, "\n");
}

void spurs_native_get_stats(spurs_native_stats_t* o)
{
    memset(o, 0, sizeof *o);
    for (int i = 0; i < SN_MAX_OVL; i++) o->jobs += atomic_load(&s_ovl[i].jobs);
    o->lists_simple = atomic_load(&s_lists_simple);
    o->lists_consumed = atomic_load(&s_lists_consumed);
    o->lists_other = atomic_load(&s_lists_other);
    o->gaps_busy = atomic_load(&s_gap_n);
    o->gaps_idle = atomic_load(&s_idle_n);
    o->native = 0;
    o->fallback = o->jobs;
}

void spurs_native_note_job_begin(spu_context* ctx, int ovl, const uint8_t* ls, uint64_t t_ns)
{
    if (!atomic_load_explicit(&s_t0_ns, memory_order_relaxed)) {
        uint64_t z = 0; atomic_compare_exchange_strong(&s_t0_ns, &z, t_ns);
        atomic_store(&s_last_print_ns, t_ns);
    }
    if (ovl < 0 || ovl >= SN_MAX_OVL) { atomic_fetch_add(&s_bad_ovl, 1); return; }
    sn_log_table(ls);
    /* the gap since this SPU thread's previous job window: policy module + kernel + any wait. Gaps over 2 ms
     * are idle time (nothing to do), not scheduling work. */
    if (t_sn.t_end) {
        const uint64_t g = t_ns - t_sn.t_end;
        if (g > 2000000u) atomic_fetch_add(&s_idle_n, 1);
        else { atomic_fetch_add(&s_gap_ns, g); atomic_fetch_add(&s_gap_n, 1); }
    }
    t_sn.t_begin = t_ns;

    sn_ovl* o = &s_ovl[ovl];
    atomic_fetch_add(&o->jobs, 1);
    int first = 0;
    if (atomic_compare_exchange_strong(&o->seen_first, &first, 1))
        fprintf(stderr, "[spurs-native] FIRST job module ovl=%d pc=0x%05X spu=%u: executor not implemented -> "
                        "fallback pm-emulated\n", ovl, ctx->pc & SPU_LS_MASK, ctx->spu_id);
}

/* The command list of the NEXT job: the policy module fetches it into LS 0xC00 while the current job runs, so at
 * the end of the window 0xC00 holds a fresh list (12 commands = 96 bytes, the next job's first). At the start of
 * a window it holds the current job's list with every executed command already cleared (all that is left is its
 * kRunJob), which says nothing about the job -- that case is "consumed". */
static void sn_note_list(int ovl, const uint8_t* ls)
{
    wws_shape_t sh;
    spurs_wws_shape(ls + WWS_LS_CMDBUF, WWS_CMD_LIST_HDR, &sh);
    if (sh.shape_simple) { atomic_fetch_add(&s_lists_simple, 1); return; }
    if (sh.n[WWS_CMD_NOP] >= 8) { atomic_fetch_add(&s_lists_consumed, 1); return; }
    atomic_fetch_add(&s_lists_other, 1);
    /* distinct-shape table: cold (only a list that is not a simple shape gets here), a tiny spin lock */
    static atomic_flag lock = ATOMIC_FLAG_INIT;
    while (atomic_flag_test_and_set_explicit(&lock, memory_order_acquire)) {}
    int known = 0;
    const int n = s_nshapes;
    for (int i = 0; i < n; i++) if (!strcmp(s_shapes[i], sh.shape)) { known = 1; break; }
    if (!known && n < SN_SHAPES) {
        memcpy(s_shapes[n], sh.shape, sizeof sh.shape);
        s_nshapes = n + 1;
        if (atomic_fetch_add(&s_miss_lines, 1) < 24)
            fprintf(stderr, "[spurs-native] MISS next-job list shape %s after ovl=%d (cmds %u: nop %u res %u use %u "
                            "unres %u dep %u run %u end %u inv %u) -> fallback pm-emulated\n", sh.shape, ovl,
                    sh.n_cmds, sh.n[0], sh.n[1], sh.n[2], sh.n[3], sh.n[4], sh.n[5], sh.n[6], sh.n[7]);
    }
    atomic_flag_clear_explicit(&lock, memory_order_release);
}

void spurs_native_note_job_end(spu_context* ctx, int ovl, uint64_t t_ns)
{
    t_sn.t_end = t_ns;
    if (ovl >= 0 && ovl < SN_MAX_OVL && t_sn.t_begin && t_ns >= t_sn.t_begin)
        atomic_fetch_add(&s_ovl[ovl].job_ns, t_ns - t_sn.t_begin);
    sn_note_list(ovl, ctx->ls);
    const uint64_t last = atomic_load(&s_last_print_ns);
    static _Atomic int s_secs = -1;
    int secs = atomic_load_explicit(&s_secs, memory_order_relaxed);
    if (secs < 0) { const char* e = getenv("PS3_SPURS_NATIVE_SEC"); secs = (e && atoi(e) > 0) ? atoi(e) : 10; atomic_store_explicit(&s_secs, secs, memory_order_relaxed); }
    uint64_t exp = last;
    if (t_ns - last >= (uint64_t)secs * 1000000000ull && atomic_compare_exchange_strong(&s_last_print_ns, &exp, t_ns))
        sn_print(t_ns);
}
