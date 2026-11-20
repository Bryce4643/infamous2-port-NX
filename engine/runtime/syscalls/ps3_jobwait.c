/*
 * ps3recomp - PS3_MAIN_JOBWAIT (see ps3_jobwait.h for the contract)
 *
 * The poll sites (guest return addresses at which the lifted code issues its usleep(1), and the guest registers
 * that hold the loop's operands at that moment), taken from the lift in work/port-switch/recompiled:
 *
 *   func_0038B43C  (wait for a job-queue token; three unrolled copies of one loop)
 *       usleep issued with ctx->lr = 0x0038B4C8 / 0x0038B4F4 / 0x0038B520
 *       r28 = &queue->sync (queue + 0x80), r27 = row index (0/1), r29 = ticket (u16)
 *       exit: min(lane u16 at row+2 .. row+0xE) >= ticket,  row = *(u32*)sync + 0x40 + 16 * idx
 *   func_0038AAB8  phase 1 (the same loop, inlined)      lr = 0x0038AB6C   r27 = sync, r29 = idx, r31 = ticket
 *   func_0038AAB8  phase 2 (func_0054CE30)               lr = 0x0038ABDC   r27 = sync, r31 = idx
 *   func_0038AA14  (func_0054CE30)                       lr = 0x0038AA3C / 0x0038AA7C / 0x0038AAA4   r31 = sync, r29 = idx
 *       exit: min(lanes) >= hdr + n where hdr is the u16 at row+0 and n counts table entries (not mirrored here)
 *
 * The registers are the PPC registers of the original code, which the lifter writes to ctx->gpr[] before the
 * lv2_syscall.  A site whose registers do not decode to a sane row is passed through to the old sleep and logged.
 *
 * Wake protocol (the standard eventcount shape, one futex word per waiting thread):
 *   waiter:  read row, publish (row, ticket, min) and active = 1 (seq_cst), re-read the row, and only if nothing
 *            happened futex_wait(wake, 0, T)
 *   writer:  store the data, fence, for every active waiter whose row overlaps: if its exit condition now holds,
 *            wake = 1 and futex_wake
 * Either the waiter's re-read sees the data or the writer sees the waiter; the futex word is compared by the
 * kernel as the thread parks, so a wake between the re-read and the park is not lost.  A writer the hooks do not
 * see costs one timeout (T) and is counted ("missed").
 */

#define PS3_JW_IMPL 1
#include "ps3_jobwait.h"
#include "../ppu/ppu_context.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(__linux__)
#  include <errno.h>
#  include <linux/futex.h>
#  include <sys/syscall.h>
#  include <unistd.h>
#  define JW_SUPPORTED 1
#elif defined(__SWITCH__)
extern uint32_t svcWaitForAddress(void* address, uint32_t arb_type, int64_t value, int64_t timeout);
extern uint32_t svcSignalToAddress(void* address, uint32_t signal_type, int32_t value, int32_t count);
#  define JW_SUPPORTED 1
#else
#  define JW_SUPPORTED 0
#endif

#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#  undef JW_SUPPORTED
#  define JW_SUPPORTED 0
#endif

extern uint8_t* vm_base;                 /* guest memory (big-endian), ppu_loader.cpp */

uint32_t g_ps3_jw_armed;                 /* header: set once */

#define JW_MAXW        8
#define JW_ROW         16u
#define JW_MAX_USEC    100u              /* only usleep(1)-style polls are taken over */
#define KIND_T         0                 /* exit condition mirrored: min(lanes) >= ticket */
#define KIND_A         1                 /* not mirrored: wake when the slowest lane advances or the header moves */
#define JW_EARLY_CAP   32u               /* consecutive early returns before the thread blocks regardless */
#define JW_COND_CAP    16u               /* consecutive "mirror says done, guest says not": site is switched off */

typedef struct jw_site {
    uint32_t lr;
    uint8_t  site, kind, sync_reg, idx_reg, ticket_reg;   /* 0xFF = none */
} jw_site;

static const jw_site k_sites[] = {
    { 0x0038B4C8u, 0, KIND_T, 28, 27, 29 },
    { 0x0038B4F4u, 0, KIND_T, 28, 27, 29 },
    { 0x0038B520u, 0, KIND_T, 28, 27, 29 },
    { 0x0038AB6Cu, 1, KIND_T, 27, 29, 31 },
    { 0x0038ABDCu, 2, KIND_A, 27, 31, 0xFF },
    { 0x0038AA3Cu, 3, KIND_A, 31, 29, 0xFF },
    { 0x0038AA7Cu, 3, KIND_A, 31, 29, 0xFF },
    { 0x0038AAA4u, 3, KIND_A, 31, 29, 0xFF },
};
#define JW_NSITES (sizeof k_sites / sizeof k_sites[0])
static const char* const k_site_name[4] = { "func_0038B43C", "func_0038AAB8.1", "func_0038AAB8.2", "func_0038AA14" };

typedef struct jw_waiter {
    _Atomic uint32_t wake;               /* futex word: 0 = parked or idle, 1 = wake requested */
    _Atomic uint32_t active;             /* 1 while armed */
    _Atomic uint32_t row, ticket, min_arm, hdr_arm, kind;   /* written before `active`, read by writers: relaxed */
    uint32_t pad[9];
} __attribute__((aligned(64))) jw_waiter;

static jw_waiter       g_w[JW_MAXW];
static _Atomic int     g_nw;
static _Atomic uint32_t g_lo = 0xFFFFFFFFu, g_hi;          /* bounding box of every row ever armed */
static __thread jw_waiter* t_w;
static __thread uint32_t   t_snap_row, t_run, t_condrun;
static __thread uint64_t   t_last_ns;
static __thread uint16_t   t_snap[8];

/* ------------------------------------------------------------------------------------------------------------
 * Counters
 * ---------------------------------------------------------------------------------------------------------- */
static struct {
    _Atomic uint64_t waits, early, woke_write, timeouts, timeouts_missed, passthrough, decode_miss;
    _Atomic uint64_t notify_overlap, notify_signal, notify_filtered, wait_ns;
    _Atomic uint64_t site_waits[4];
    _Atomic uint64_t degraded_waits, race_done, early_capped;
} S;
#define CNT(x) atomic_fetch_add_explicit(&S.x, 1, memory_order_relaxed)

static _Atomic int      s_site_armed[4];
static _Atomic int      s_site_off[4];
static _Atomic int      s_degrade[4];
static _Atomic uint32_t s_T_cur[4], s_good[4];     /* per site: the current timeout, waits in a row that ended by a write */
static _Atomic uint64_t s_next_log_ns;

/* ------------------------------------------------------------------------------------------------------------
 * Configuration
 * ---------------------------------------------------------------------------------------------------------- */
static _Atomic int s_cfg_state;          /* 0 unread, 1 being read, 2 final */
static int         s_on;
static uint32_t    s_T_us = 150, s_Tmax_us = 2000, s_sites = 15, s_log_s = 10, s_miss_s = 30;
static uint64_t    s_start_ns;

static uint64_t jw_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void jw_cfg_banner(void)
{
    s_start_ns = jw_now_ns();
    if (!JW_SUPPORTED)
        fprintf(stderr, "[jobwait] PS3_MAIN_JOBWAIT unsupported on this host (no futex / address arbiter): off\n");
    else if (s_on)
        fprintf(stderr, "[jobwait] ON: SPU job polls (usleep from func_0038B43C / func_0038AAB8 / func_0038AA14) wait on the sync "
                        "row instead of nanosleep; timeout %u us (grows to %u us while every wait ends by a write), sites 0x%X, counters every %u s "
                        "(PS3_MAIN_JOBWAIT / _US / _MAX_US / _SITES / _LOG)\n", s_T_us, s_Tmax_us, s_sites, s_log_s);
    else
        fprintf(stderr, "[jobwait] off (PS3_MAIN_JOBWAIT is not 1)\n");
    fflush(stderr);
    s_next_log_ns = s_start_ns + (uint64_t)s_log_s * 1000000000ull;
}

static void jw_cfg(void)
{
    if (__builtin_expect(atomic_load_explicit(&s_cfg_state, memory_order_acquire) == 2, 1)) return;
    int expect = 0;
    if (!atomic_compare_exchange_strong(&s_cfg_state, &expect, 1)) {
        while (atomic_load_explicit(&s_cfg_state, memory_order_acquire) != 2) { }
        return;
    }
    const char* e = getenv("PS3_MAIN_JOBWAIT");
    s_on = e && atoi(e) == 1;
    if ((e = getenv("PS3_MAIN_JOBWAIT_US")) && atoi(e) > 0) s_T_us = (uint32_t)atoi(e);
    if ((e = getenv("PS3_MAIN_JOBWAIT_MAX_US")) && atoi(e) > 0) s_Tmax_us = (uint32_t)atoi(e);
    if ((e = getenv("PS3_MAIN_JOBWAIT_SITES"))) s_sites = (uint32_t)strtoul(e, 0, 0) & 15u;
    if ((e = getenv("PS3_MAIN_JOBWAIT_LOG"))) s_log_s = (uint32_t)atoi(e);
    if ((e = getenv("PS3_MAIN_JOBWAIT_MISS_S")) && atoi(e) > 0) s_miss_s = (uint32_t)atoi(e);   /* when "no site armed" is reported */
    if (s_T_us > 100000) s_T_us = 100000;
    if (s_Tmax_us > 100000) s_Tmax_us = 100000;
    if (s_Tmax_us < s_T_us) s_Tmax_us = s_T_us;
    if (!JW_SUPPORTED) s_on = 0;
    jw_cfg_banner();
    atomic_store_explicit(&s_cfg_state, 2, memory_order_release);
}

int ps3_jobwait_configure(int enable, uint32_t timeout_us, uint32_t site_mask, uint32_t log_seconds)
{
    int expect = 0;
    if (!atomic_compare_exchange_strong(&s_cfg_state, &expect, 1)) return 0;
    s_on = enable && JW_SUPPORTED;
    s_T_us = timeout_us ? (timeout_us > 100000 ? 100000 : timeout_us) : 150;
    s_sites = site_mask & 15u;
    s_log_s = log_seconds;
    s_Tmax_us = s_T_us;                      /* explicit configuration: a fixed timeout */
    jw_cfg_banner();
    atomic_store_explicit(&s_cfg_state, 2, memory_order_release);
    return 1;
}

void ps3_jobwait_get_stats(ps3_jobwait_stats* o)
{
    o->waits = S.waits; o->early = S.early; o->woke_write = S.woke_write; o->timeouts = S.timeouts;
    o->timeouts_missed = S.timeouts_missed; o->passthrough = S.passthrough; o->decode_miss = S.decode_miss;
    o->notify_overlap = S.notify_overlap; o->notify_signal = S.notify_signal; o->notify_filtered = S.notify_filtered;
    o->wait_ns = S.wait_ns;
    for (int i = 0; i < 4; i++) o->site_waits[i] = S.site_waits[i];
}

uint32_t ps3_jobwait_timeout_us(int site)
{
    if (site < 0 || site > 3) return 0;
    const uint32_t t = atomic_load_explicit(&s_T_cur[site], memory_order_relaxed);
    return t < s_T_us ? s_T_us : t;
}

/* ------------------------------------------------------------------------------------------------------------
 * The kernel primitive
 * ---------------------------------------------------------------------------------------------------------- */
static void jw_futex_wait(_Atomic uint32_t* a, uint32_t expect, uint64_t ns)
{
#if defined(__linux__) && JW_SUPPORTED
    struct timespec ts = { (time_t)(ns / 1000000000ull), (long)(ns % 1000000000ull) };
    syscall(SYS_futex, (uint32_t*)a, FUTEX_WAIT_PRIVATE, expect, &ts, NULL, 0);
#elif defined(__SWITCH__) && JW_SUPPORTED
    svcWaitForAddress((void*)a, 2 /* ArbitrationType_WaitIfEqual */, (int64_t)(int32_t)expect, (int64_t)ns);
#else
    (void)a; (void)expect; (void)ns;
#endif
}

static void jw_futex_wake(_Atomic uint32_t* a)
{
#if defined(__linux__) && JW_SUPPORTED
    syscall(SYS_futex, (uint32_t*)a, FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
#elif defined(__SWITCH__) && JW_SUPPORTED
    svcSignalToAddress((void*)a, 0 /* SignalType_Signal */, 0, 1);
#else
    (void)a;
#endif
}

/* ------------------------------------------------------------------------------------------------------------
 * Guest memory (big-endian), read with acquire loads
 * ---------------------------------------------------------------------------------------------------------- */
static inline uint16_t jw_ld16(uint32_t ea)
{
    return __builtin_bswap16(__atomic_load_n((const uint16_t*)(vm_base + ea), __ATOMIC_ACQUIRE));
}
static inline uint32_t jw_ld32(uint32_t ea)
{
    return __builtin_bswap32(__atomic_load_n((const uint32_t*)(vm_base + ea), __ATOMIC_ACQUIRE));
}

/* A row is one u16 hdr word and seven u16 lanes: 16 bytes.  Every word is an acquire load (ldarh on AArch64), so the
 * whole read is ordered after the waiter's seq_cst store of `active` (store-release then load-acquire stay in order,
 * ARMv8 RCsc); a plain memcpy of the row could be satisfied before that store and break the handshake. */
typedef struct { uint16_t hdr, min; uint16_t w[8]; } jw_row;

static void jw_read_row(uint32_t row, jw_row* r)
{
    uint16_t m = 0xFFFFu;
    for (int i = 0; i < 8; i++) r->w[i] = jw_ld16(row + 2u * (uint32_t)i);
    r->hdr = r->w[0];
    for (int i = 1; i < 8; i++) if (r->w[i] < m) m = r->w[i];
    r->min = m;
}

/* The exit condition, from the waiter's published parameters. */
static int jw_cond(const jw_waiter* w)
{
    jw_row r;
    const uint32_t row = atomic_load_explicit(&w->row, memory_order_relaxed);
    jw_read_row(row, &r);
    if (atomic_load_explicit(&w->kind, memory_order_relaxed) == KIND_T)
        return r.min >= atomic_load_explicit(&w->ticket, memory_order_relaxed);
    return r.min > atomic_load_explicit(&w->min_arm, memory_order_relaxed) || r.hdr != atomic_load_explicit(&w->hdr_arm, memory_order_relaxed);
}

/* ------------------------------------------------------------------------------------------------------------
 * Writers
 * ---------------------------------------------------------------------------------------------------------- */
void ps3_jobwait_notify(uint32_t ea, uint32_t size)
{
    if (!__atomic_load_n(&g_ps3_jw_armed, __ATOMIC_RELAXED) || size == 0) return;
    const uint64_t end = (uint64_t)ea + size;
    if (end <= atomic_load_explicit(&g_lo, memory_order_relaxed) || ea >= atomic_load_explicit(&g_hi, memory_order_relaxed))
        return;
    atomic_thread_fence(memory_order_seq_cst);         /* the data store before this, the active loads after it */
    const int n = atomic_load_explicit(&g_nw, memory_order_acquire);
    for (int i = 0; i < n; i++) {
        jw_waiter* w = &g_w[i];
        if (!atomic_load_explicit(&w->active, memory_order_relaxed)) continue;
        const uint32_t rl = atomic_load_explicit(&w->row, memory_order_relaxed);
        if (end <= rl || ea >= rl + JW_ROW) continue;
        CNT(notify_overlap);
        if (jw_cond(w)) {
            if (atomic_exchange_explicit(&w->wake, 1, memory_order_seq_cst) == 0) {
                jw_futex_wake(&w->wake);
                CNT(notify_signal);
            }
        } else {
            CNT(notify_filtered);
        }
    }
}

/* ------------------------------------------------------------------------------------------------------------
 * The waiter
 * ---------------------------------------------------------------------------------------------------------- */
static jw_waiter* jw_my_waiter(void)
{
    if (t_w) return t_w;
    int mine = atomic_load_explicit(&g_nw, memory_order_relaxed);
    for (;;) {
        if (mine >= JW_MAXW) return NULL;
        if (atomic_compare_exchange_weak_explicit(&g_nw, &mine, mine + 1, memory_order_acq_rel, memory_order_relaxed)) break;
    }
    t_w = &g_w[mine];
    return t_w;
}

static void jw_box_grow(uint32_t lo, uint32_t hi)
{
    uint32_t v = atomic_load_explicit(&g_lo, memory_order_relaxed);
    while (lo < v && !atomic_compare_exchange_weak_explicit(&g_lo, &v, lo, memory_order_relaxed, memory_order_relaxed)) { }
    v = atomic_load_explicit(&g_hi, memory_order_relaxed);
    while (hi > v && !atomic_compare_exchange_weak_explicit(&g_hi, &v, hi, memory_order_relaxed, memory_order_relaxed)) { }
}

/* Unmatched short sleeps: so that "the expected poll site never showed up" can be said with an address. */
static struct { _Atomic uint32_t lr, n; } s_hist[16];
static void jw_hist_add(uint32_t lr)
{
    for (int i = 0; i < 16; i++) {
        uint32_t v = atomic_load_explicit(&s_hist[i].lr, memory_order_relaxed);
        if (v == lr) { atomic_fetch_add_explicit(&s_hist[i].n, 1, memory_order_relaxed); return; }
        if (v == 0) {
            uint32_t z = 0;
            if (atomic_compare_exchange_strong(&s_hist[i].lr, &z, lr) || z == lr) {
                atomic_fetch_add_explicit(&s_hist[i].n, 1, memory_order_relaxed);
                return;
            }
        }
    }
}

static void jw_log_tick(uint64_t now)
{
    if (!s_log_s) return;
    uint64_t due = atomic_load_explicit(&s_next_log_ns, memory_order_relaxed);
    if (now < due) return;
    if (!atomic_compare_exchange_strong(&s_next_log_ns, &due, now + (uint64_t)s_log_s * 1000000000ull)) return;
    ps3_jobwait_stats s; ps3_jobwait_get_stats(&s);
    fprintf(stderr, "[jobwait] t=%llus waits %llu (token %llu, aab8.1 %llu, aab8.2 %llu, aa14 %llu): woken by write %llu, "
                    "timeout %llu (missed write %llu), early %llu | notify: overlap %llu, signalled %llu, wakes avoided by the "
                    "exit-condition filter %llu | blocked %llu ms (~%llu polls at 50 us) | passthrough %llu "
                    "(early-capped %llu), decode miss %llu, degraded waits %llu, mirror-done-but-guest-not %llu\n",
            (unsigned long long)((now - s_start_ns) / 1000000000ull), (unsigned long long)s.waits,
            (unsigned long long)s.site_waits[0], (unsigned long long)s.site_waits[1], (unsigned long long)s.site_waits[2],
            (unsigned long long)s.site_waits[3], (unsigned long long)s.woke_write, (unsigned long long)s.timeouts,
            (unsigned long long)s.timeouts_missed, (unsigned long long)s.early, (unsigned long long)s.notify_overlap,
            (unsigned long long)s.notify_signal, (unsigned long long)s.notify_filtered, (unsigned long long)(s.wait_ns / 1000000ull),
            (unsigned long long)(s.wait_ns / 50000ull), (unsigned long long)s.passthrough, (unsigned long long)S.early_capped,
            (unsigned long long)s.decode_miss,
            (unsigned long long)S.degraded_waits, (unsigned long long)S.race_done);
    if (!s_site_armed[0] && !s_site_armed[1] && !s_site_armed[2] && !s_site_armed[3] && now - s_start_ns > (uint64_t)s_miss_s * 1000000000ull) {
        fprintf(stderr, "[jobwait] MISS: no poll site was armed in %llu s; short usleeps seen from guest lr:",
                (unsigned long long)((now - s_start_ns) / 1000000000ull));
        for (int i = 0; i < 16; i++)
            if (s_hist[i].lr) fprintf(stderr, " 0x%08X x%u", s_hist[i].lr, (unsigned)s_hist[i].n);
        fprintf(stderr, " (expected 0x0038B4C8/F4/0x0038B520, 0x0038AB6C, 0x0038ABDC, 0x0038AA3C/7C/A4)\n");
    }
    fflush(stderr);
}

static const jw_site* jw_find(uint32_t lr)
{
    for (unsigned i = 0; i < JW_NSITES; i++)
        if (k_sites[i].lr == lr) return &k_sites[i];
    return NULL;
}

static void jw_log_decode_miss(const jw_site* st, uint32_t lr, uint32_t sync, uint32_t idx, uint32_t ticket, uint32_t base)
{
    static _Atomic int n;
    CNT(decode_miss);
    if (atomic_fetch_add(&n, 1) < 8)
        fprintf(stderr, "[jobwait] MISS: site %s lr=0x%08X registers do not decode (sync ptr 0x%08X, row base 0x%08X, idx %u, "
                        "ticket %u); left on the plain sleep\n", k_site_name[st->site], lr, sync, base, idx, ticket);
}

int ps3_jobwait_usleep(struct ppu_context* ctx, uint64_t usec)
{
    jw_cfg();
    if (!s_on || usec == 0 || usec > JW_MAX_USEC || !vm_base) return 0;
    const uint32_t lr = (uint32_t)ctx->lr;
    const jw_site* st = jw_find(lr);
    if (!st) {
        static __thread unsigned t_pt;
        if (!s_site_armed[0] && !s_site_armed[1] && !s_site_armed[2] && !s_site_armed[3]) {
            jw_hist_add(lr);
            if ((++t_pt & 1023u) == 0) jw_log_tick(jw_now_ns());       /* so that "no site armed" is reported even if none ever matches */
        }
        CNT(passthrough);
        return 0;
    }
    const unsigned site = st->site;
    if (!(s_sites & (1u << site)) || atomic_load_explicit(&s_site_off[site], memory_order_relaxed)) { CNT(passthrough); return 0; }

    /* Decode the row from the guest registers; anything odd is a MISS and the old sleep runs. */
    const uint32_t sync = (uint32_t)ctx->gpr[st->sync_reg];
    const uint32_t idx = (uint32_t)ctx->gpr[st->idx_reg];
    const uint32_t ticket = st->ticket_reg == 0xFF ? 0 : (uint32_t)ctx->gpr[st->ticket_reg];
    uint32_t base = 0;
    if (sync < 0x10000u || (sync & 3u) || sync > 0xFFFFFFF0u || idx > 7u || (st->kind == KIND_T && (idx > 1u || ticket > 0xFFFFu))) {
        jw_log_decode_miss(st, lr, sync, idx, ticket, 0); CNT(passthrough); return 0;
    }
    base = jw_ld32(sync);
    const uint64_t row64 = (uint64_t)base + 0x40u + 16ull * idx;
    if (base < 0x10000u || (base & 15u) || row64 + JW_ROW > 0x100000000ull) {   /* rows are 16-byte aligned: the acquire loads below need it */
        jw_log_decode_miss(st, lr, sync, idx, ticket, base); CNT(passthrough); return 0;
    }
    const uint32_t row = (uint32_t)row64;
    jw_waiter* w = jw_my_waiter();
    if (!w) {
        static _Atomic int said;
        CNT(passthrough);
        if (!atomic_exchange(&said, 1))
            fprintf(stderr, "[jobwait] MISS: more than %d guest threads poll the job sites; the others stay on the plain sleep\n", JW_MAXW);
        return 0;
    }
    const uint64_t tn = jw_now_ns();
    if (t_run && tn - t_last_ns > 1000000ull) t_run = 0;       /* a new wait: the early-return run counts back-to-back polls only */
    t_last_ns = tn;

    jw_row r0;
    jw_read_row(row, &r0);
    if (!atomic_exchange(&s_site_armed[site], 1)) {
        fprintf(stderr, "[jobwait] ARM site %s lr=0x%08X tid=%u row=0x%08X (sync ptr 0x%08X -> base 0x%08X, idx %u) %s ticket %u "
                        "hdr %u lanes min %u row %04X %04X %04X %04X %04X %04X %04X %04X\n",
                k_site_name[site], lr, (unsigned)ctx->thread_id, row, sync, base, idx, st->kind == KIND_T ? "mirrored" : "wake-on-advance",
                ticket, r0.hdr, r0.min, r0.w[0], r0.w[1], r0.w[2], r0.w[3], r0.w[4], r0.w[5], r0.w[6], r0.w[7]);
        fflush(stderr);
    }

    /* Arm: publish what the writers need, then the active flag with a full barrier. */
    atomic_store_explicit(&w->row, row, memory_order_relaxed); atomic_store_explicit(&w->ticket, ticket, memory_order_relaxed);
    atomic_store_explicit(&w->min_arm, r0.min, memory_order_relaxed); atomic_store_explicit(&w->hdr_arm, r0.hdr, memory_order_relaxed);
    atomic_store_explicit(&w->kind, st->kind, memory_order_relaxed);
    atomic_store_explicit(&w->wake, 0, memory_order_relaxed);
    jw_box_grow(row, row + JW_ROW);
    __atomic_store_n(&g_ps3_jw_armed, 1, __ATOMIC_RELEASE);
    atomic_store_explicit(&w->active, 1, memory_order_seq_cst);

    /* Lost-wake closure.  1: the row differs from how this thread left it last time (a write landed between its
     * return and now: it may or may not have been seen by the guest's check).  2: the row differs from what was read
     * just before arming, or the mirrored condition already holds.  The re-read above is the waiter half of the
     * handshake with ps3_jobwait_notify (store active, fence, load the data): it is NEVER skipped, or a write
     * landing between the arm and the park would go unnoticed for a whole timeout. */
    int early = 0, cond_early = 0;
    jw_row r1;
    jw_read_row(row, &r1);
    if (t_snap_row == row && memcmp(t_snap, r0.w, JW_ROW) != 0) early = 1;
    else if (memcmp(r0.w, r1.w, JW_ROW) != 0) early = 1;
    else if (st->kind == KIND_T && r1.min >= ticket) { early = 1; cond_early = 1; }
#ifdef PS3_JW_TEST_NO_CLOSURE
    early = 0; cond_early = 0;               /* test mutant (tests/): no lost-wake closure, to show the race test notices */
#endif
    if (early) {
        atomic_store_explicit(&w->active, 0, memory_order_seq_cst);
        t_snap_row = row; memcpy(t_snap, r1.w, JW_ROW);
        if (t_run >= JW_EARLY_CAP) {
            /* The guest keeps polling a row that keeps changing (or a decode that keeps looking done): stop being
             * clever for this call, the old sleep runs, and the count starts over. */
            t_run = 0; CNT(early_capped); CNT(passthrough);
            return 0;
        }
        t_run++;
        CNT(early);
        if (cond_early) {
            CNT(race_done);
            if (++t_condrun >= JW_COND_CAP) {
                atomic_store(&s_site_off[site], 1);
                fprintf(stderr, "[jobwait] MISMATCH: site %s: the mirrored exit condition held %u polls in a row while the guest "
                                "kept polling (row 0x%08X ticket %u min %u): decode is wrong, site switched off\n",
                        k_site_name[site], t_condrun, row, ticket, r1.min);
            }
        } else t_condrun = 0;
        jw_log_tick(tn);
        return 1;
    }
    t_run = 0; t_condrun = 0;

    /* Park. */
    uint32_t T = atomic_load_explicit(&s_T_cur[site], memory_order_relaxed);
    if (T < s_T_us) T = s_T_us;
    if (atomic_load_explicit(&s_degrade[site], memory_order_relaxed) > 0) {
        if (T > 30) T = 30;
        atomic_fetch_sub_explicit(&s_degrade[site], 1, memory_order_relaxed);
        CNT(degraded_waits);
    }
    const uint64_t t0 = jw_now_ns();
    jw_futex_wait(&w->wake, 0, (uint64_t)T * 1000ull);
    const uint64_t t1 = jw_now_ns();
    atomic_store_explicit(&w->active, 0, memory_order_seq_cst);
    const uint32_t woke = atomic_exchange_explicit(&w->wake, 0, memory_order_seq_cst);
    CNT(waits); atomic_fetch_add_explicit(&S.site_waits[site], 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&S.wait_ns, t1 - t0, memory_order_relaxed);
    if (woke) {
        CNT(woke_write);
        /* writers are being heard: let the timeout (only a safety net) grow */
        if (atomic_fetch_add_explicit(&s_good[site], 1, memory_order_relaxed) + 1 >= 32) {
            atomic_store_explicit(&s_good[site], 0, memory_order_relaxed);
            if (T < s_Tmax_us) atomic_store_explicit(&s_T_cur[site], T * 2 > s_Tmax_us ? s_Tmax_us : T * 2, memory_order_relaxed);
        }
    } else if (jw_cond(w)) {
        /* Timed out, yet the exit condition holds: whoever made it true did not pass through a hook. */
        CNT(timeouts_missed); CNT(timeouts);
        atomic_store(&s_degrade[site], 64);
        atomic_store(&s_T_cur[site], s_T_us); atomic_store(&s_good[site], 0);
        static _Atomic int nm;
        if (atomic_fetch_add(&nm, 1) < 16)
            fprintf(stderr, "[jobwait] MISSED WRITE: site %s row 0x%08X ticket %u became true with no notify (a writer outside the "
                            "SPU PUT / lock-line hooks); waits at this site shortened to 30 us for 64 polls\n",
                    k_site_name[site], row, ticket);
    } else {
        CNT(timeouts);
    }
    jw_row r2;
    jw_read_row(row, &r2);
    t_snap_row = row; memcpy(t_snap, r2.w, JW_ROW);
    jw_log_tick(t1);
    return 1;
}
