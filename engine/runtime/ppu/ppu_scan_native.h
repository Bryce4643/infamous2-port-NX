/*
 * ppu_scan_native -- native bodies for the main thread's "is this SPU job done" scan (PS3_MAIN_SCAN_NATIVE)
 *
 * Included once by ppu_loader.cpp (after ppu_hook_call) and by the real-path test
 * (runtime/ppu/tests/scan/).  Needs the lifted ppu_recomp.h (the guest accessors: ppu_mm, vm_read*_mm, the page map).
 *
 * inFAMOUS 2 v1.04 polls its SPU jobs from game code in four lifted functions, all on MAIN:
 *
 *   func_0038ABF8(r3 object, r4 token)   one check.  The token is {s8 slot, u8 generation, u16 ticket}.  The object
 *       keeps the generation of its two sync rows (+0xB8, +0xD4) and the address of the sync block (+0x80).  No row
 *       with the token's generation: the token is stale = done.  Else row = sync + 0x40 + 16*i, a u16 header and
 *       seven u16 lane counters (one per SPU); done = min(lanes) >= ticket.  Returns 0 / 1 in r3.
 *   func_00032F24(r3 job)                status 1 running / 2 done: byte +0x66C counts the tokens, the token is at
 *       +0x610 (slot byte, -1 = none); slot -> object table[slot] (0x180 each) -> func_0038ABF8.  Done clears +0x66C.
 *       With the count 0 it runs a virtual call and two guest functions (declined: the lifted body does it).
 *   func_00323D8C(r3 entity)             +0x1D8 != 0 or +0x190 == 0: a virtual call (declined); else func_00032F24 on
 *       the job at +0x190; 2 = done -> the completion calls (declined: the lifted body does it).
 *   func_0029A8EC(r3 manager)            drain: walks the pending-token list (head at +0x40144, link at node +0x20,
 *       token at node +0x18) and completes the finished ones, and starts over until the list is empty.  It never
 *       sleeps: a busy wait on the SPU workers.
 *
 * The lifter leaves a hook slot at each entry (PPU_HOOK_FILE_EXTRA, switch/hooks-switch.txt; include/ps3emu/ppu_hooks.h).
 * A hook here either finishes the call natively or DECLINES: ppu_hook_call runs the lifted body, so everything it does
 * not handle is the lifted code, unchanged.  A native result is the lifted function's result exactly:
 *   - every register the lifted exits write back to the context, with the values they write (r3 result, r4, r5, r8, r9,
 *     r10 as func_0038ABF8 leaves them); every other register keeps its entry value, as in the lifted function;
 *   - every guest store, with the lifted function's value and address (the dead stack frames included: a game that
 *     reads a stale stack slot must see the same word), and the page-map / reservation protocol of vm_write*_mm;
 *   - the guest loads through the same accessors (vm_read*_mm: a pointer outside the inline range takes the
 *     out-of-line accessor), in the lifted order wherever an order is observable: the lane word read before the lwsync,
 *     the barrier (PPU_FENCE(acq_rel), a dmb ish on arm64: the same acquire the lifted loads have), then the rest of
 *     the row.  Lanes are read as ONE 16-byte load after the barrier (each lane is still one aligned halfword access).
 * What it must not be: a different order of a store and a load that touch the same word.  Loads the lifted code issues
 * between its frame stores are therefore tested against the frame (the whole span of the stack frames the lifted call
 * chain writes) and the call declines if one lands in it.
 *
 * Switches (read once, in ppu_scan_native_init, called from ppu_run):
 *   PS3_MAIN_SCAN_NATIVE=1           on.  Default OFF (until the hardware has run it): the slots stay empty, the lifted code
 *                                    runs as before, at the cost of a slot load and a branch per call
 *   PS3_MAIN_SCAN_NATIVE_FUNCS=<m>   1 func_0038ABF8, 2 func_00032F24, 4 func_00323D8C, 8 func_0029A8EC (default 15)
 *   PS3_MAIN_SCAN_NATIVE_LOG=<s>     seconds between counter lines (default 10, 0 = none)
 *   PS3_MAIN_SCAN_IDLE_SLEEP_US=<n>  func_0029A8EC only: while the drain finds nothing to complete, sleep n us between
 *                                    passes (after PS3_MAIN_SCAN_IDLE_SPIN passes, default 64) instead of re-scanning
 *                                    flat out.  Default 0 = never sleep.  A different CPU profile, the same results.
 */
#ifndef PPU_SCAN_NATIVE_H
#define PPU_SCAN_NATIVE_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

extern "C" unsigned long long ps3_qpc_us(void);

namespace ppsn {

#define PPSN_LIKELY(x)   __builtin_expect(!!(x), 1)
#define PPSN_UNLIKELY(x) __builtin_expect(!!(x), 0)

typedef uint16_t u16x8 __attribute__((vector_size(16)));
typedef uint8_t  u8x16 __attribute__((vector_size(16)));
typedef u8x16    u8x16u __attribute__((aligned(1)));

enum { F_ABF8 = 0, F_32F24 = 1, F_323D8C = 2, F_29A8EC = 3, NF = 4 };
static const uint32_t kAddr[NF] = { 0x0038ABF8u, 0x00032F24u, 0x00323D8Cu, 0x0029A8ECu };
static const char* const kName[NF] = { "func_0038ABF8", "func_00032F24", "func_00323D8C", "func_0029A8EC" };
/* why a call was declined (the lifted body ran) */
enum { D_STACK = 0, D_ALIAS, D_COUNT0, D_VIRT, D_DONE, ND };
static const char* const kWhy[ND] = { "stack", "alias", "count0", "virtual", "done" };

/* counters: plain relaxed load + store (no read-modify-write: no ldxr loop on arm64; a lost count is harmless) */
static uint64_t g_calls[NF], g_decl[NF][ND];                  /* native = calls - declines (29A8EC: every call) */
static uint64_t g_abf8_out[3];                                /* the row check of a hooked call: stale token, done, still running */
static uint64_t g_drain_idle_calls, g_drain_idle_passes, g_drain_idle_sleeps, g_drain_nodes;
static uint32_t g_first;                                      /* bit per function: its first-call line is out */
static unsigned long long g_t0_us, g_next_us, g_log_us = 10000000ull;
static uint32_t g_enabled_mask, g_idle_sleep_us, g_idle_spin = 64;

static inline void bump(uint64_t& c) { __atomic_store_n(&c, __atomic_load_n(&c, __ATOMIC_RELAXED) + 1, __ATOMIC_RELAXED); }
static inline void bump_n(uint64_t& c, uint64_t n) { __atomic_store_n(&c, __atomic_load_n(&c, __ATOMIC_RELAXED) + n, __ATOMIC_RELAXED); }
static inline uint64_t ld(const uint64_t& c) { return __atomic_load_n(&c, __ATOMIC_RELAXED); }

/* ---- guest access: the lifted code's own accessors -------------------------------------------------------------- */
static inline uint8_t  rd8 (const ppu_mm& m, uint64_t a) { return vm_read8_mm(&m, a); }
static inline uint16_t rd16(const ppu_mm& m, uint64_t a) { return vm_read16_mm(&m, a); }
static inline uint32_t rd32(const ppu_mm& m, uint64_t a) { return vm_read32_mm(&m, a); }
static inline void     wr8 (const ppu_mm& m, uint64_t a, uint8_t v) { vm_write8_mm(&m, a, v); }
static inline void     wr64(const ppu_mm& m, uint64_t a, uint64_t v) { vm_write64_mm(&m, a, v); }
static inline int      in  (const ppu_mm& m, uint32_t ea, uint32_t n) { return vm_mm_in(&m, ea, n); }
static inline uint32_t rotl32(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }

/* [a, a + n) meets [lo, lo + size) (no wrap: the caller tested the span with in()) */
static inline int hit(uint32_t a, uint32_t n, uint32_t lo, uint32_t size)
{
    return (uint32_t)(a + (n - 1u) - lo) < size + (n - 1u);
}

/* PPU_TOC_LD32 (ppu_recomp.h) with the accessor of this file */
static inline uint32_t toc_ld32(const ppu_mm& m, uint64_t r2, int64_t d, int k, uint32_t val)
{
    if (r2 == PPU_TOC_BASE && PPU_TOC_OK(k)) return val;
    return rd32(m, r2 + (uint64_t)d);
}
static inline int toc_folded(uint64_t r2, int k) { return r2 == PPU_TOC_BASE && PPU_TOC_OK(k); }

/* N doubleword stores of one stack frame chain, in distinct slots (so their order is not observable), as
 * vm_write64_mm does them one by one: on a page whose store fast path is on, plain stores, one signal fence, one
 * re-check of the page map (a page that lost the fast path meanwhile gets ppu_store_pm_recheck for every store,
 * which only notifies lines an SPU has reserved); anything else store by store through the accessor.
 * Precondition: every [ea, ea + 8) is inside the gate range (the caller tested the whole frame). */
template <int N>
static inline void st_run(const ppu_mm& m, const uint32_t (&ea)[N], const uint64_t (&v)[N], uint32_t lo, uint32_t hi)
{   /* lo / hi: the lowest and the highest slot of the run */
    if (PPSN_LIKELY(((lo ^ (hi + 7u)) >> 12) == 0 && vm_pm_fast(lo))) {
        for (int i = 0; i < N; i++) VM_MM_ST(uint64_t, &m, ea[i], __builtin_bswap64(v[i]));
        __atomic_signal_fence(__ATOMIC_SEQ_CST);
        if (PPSN_UNLIKELY(!vm_pm_fast(lo))) for (int i = 0; i < N; i++) ppu_store_pm_recheck(ea[i], 8);
        return;
    }
    for (int i = 0; i < N; i++) wr64(m, ea[i], v[i]);
}

/* ---- func_0038ABF8 ----------------------------------------------------------------------------------------------- */
struct Row {
    uint32_t result;     /* r3 / r10: 1 = done */
    uint32_t r4;         /* the row address (1 for a stale token) */
    uint32_t r5;         /* the ticket (row path only) */
    uint32_t r9;         /* min of the first six lanes (row path) / the token's generation (stale) */
    uint32_t early;      /* 1: no row has the token's generation */
};

/* The lifted function's reads, in its order, and its result registers.  obj = r3, tok = r4 (full 64 bits). */
static inline __attribute__((always_inline)) void abf8_eval(const ppu_mm& m, uint64_t obj, uint64_t tok, Row& o)
{
    const uint32_t g0 = rd8(m, obj + 0xB8);
    const uint32_t gt = rd8(m, tok + 1);
    uint32_t row = 0;
    if (g0 != gt) {
        const uint32_t g1 = rd8(m, obj + 0xD4);
        if (g1 != gt) { o.early = 1; o.result = 1; o.r4 = 1; o.r5 = 0; o.r9 = gt; return; }
        row = 1;
    }
    o.early = 0;
    const uint32_t ticket = rd16(m, tok + 2);
    const uint32_t base = rd32(m, (uint32_t)(obj + 0x80));
    const uint32_t row_ea = (uint32_t)(((uint64_t)row << 4) + (uint64_t)base + 0x40u);
    const uint32_t lane0 = rd16(m, (uint64_t)row_ea + 2);      /* read before the barrier */
    PPU_FENCE(acq_rel);                                         /* lwsync */
    uint32_t r9, fin;
    if (PPSN_LIKELY(in(m, row_ea, 16))) {
        /* the other six lanes (+4 .. +0xE) in one load, after the barrier; the header (+0) and lane 0 (+2) are masked */
        const u8x16 raw = *(const volatile u8x16u*)(m.vb + row_ea);
        const u16x8 h = (u16x8)__builtin_shufflevector(raw, raw, 1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
        const u16x8 keep = { 0xFFFF, 0xFFFF, 0, 0, 0, 0, 0, 0xFFFF };              /* h0 header, h1 lane 0, h7 lane 6 */
        const uint32_t mid = (uint32_t)__builtin_reduce_min(h | keep);               /* lanes 1..5 */
        r9 = lane0 < mid ? lane0 : mid;                                              /* lanes 0..5 */
        const uint32_t l6 = h[7];
        fin = r9 < l6 ? r9 : l6;                                                     /* all seven */
    } else {                                                                         /* the lifted per-lane reads */
        uint32_t r0 = lane0, v;
        v = rd16(m, (uint64_t)row_ea + 4);  if (v < r0) r0 = v;
        v = rd16(m, (uint64_t)row_ea + 6);  if (r0 > v) r0 = v;
        v = rd16(m, (uint64_t)row_ea + 8);  if (r0 > v) r0 = v;
        v = rd16(m, (uint64_t)row_ea + 10); if (r0 > v) r0 = v;
        v = rd16(m, (uint64_t)row_ea + 12); r9 = r0 > v ? v : r0;
        v = rd16(m, (uint64_t)row_ea + 14); fin = v < r9 ? v : r9;
    }
    o.result = fin >= ticket ? 1u : 0u;
    o.r4 = row_ea; o.r5 = ticket; o.r9 = r9;
}

/* the registers func_0038ABF8's two exits write back (r1 is unchanged: the frame is popped) */
static inline void abf8_commit(ppu_context* ctx, const Row& o, uint64_t tok)
{
    ctx->gpr[3] = o.result; ctx->gpr[4] = o.r4; ctx->gpr[8] = tok; ctx->gpr[9] = o.r9; ctx->gpr[10] = o.result;
    if (!o.early) ctx->gpr[5] = o.r5;
}

static void first_call(int f, const ppu_context* ctx);
static inline void tick(int f);
static inline uint64_t native_of(int f);
static inline void decline(ppu_context* ctx, ppu_hook_body body, int f, int why)
{
    bump(g_decl[f][why]);
    ppu_hook_call(ctx, body);
}

static void hook_abf8(ppu_context* ctx, ppu_hook_body body)
{
    if (PPSN_UNLIKELY(!(g_first & 1u))) first_call(F_ABF8, ctx);
    bump(g_calls[F_ABF8]);
    const ppu_mm m = ppu_mm_take();
    const uint64_t r1 = ctx->gpr[1];
    const uint32_t fc = (uint32_t)(r1 - 0x80u);
    if (PPSN_UNLIKELY(!in(m, fc, 0x98))) { decline(ctx, body, F_ABF8, D_STACK); return; }
    { const uint32_t ea[2] = { fc, fc + 0x90u }; const uint64_t v[2] = { r1, ctx->lr }; st_run<2>(m, ea, v, fc, fc + 0x90u); }
    const uint64_t tok = ctx->gpr[4];
    Row o;
    abf8_eval(m, ctx->gpr[3], tok, o);
    abf8_commit(ctx, o, tok);
    bump(g_abf8_out[o.early ? 0 : o.result ? 1 : 2]);
    tick(F_ABF8);
}

/* ---- func_00032F24 ------------------------------------------------------------------------------------------------ */
static inline uint32_t slot_to_object(uint32_t tab, int32_t idx)
{   /* rlwinm 9,0,22 minus rlwinm 7,0,24 on the sign-extended slot byte (idx * 0x180), plus the table, mod 2^32 */
    const uint32_t w = (uint32_t)idx;
    const uint64_t r11 = (uint64_t)(rotl32(w, 9) & 0xFFFFFE00u) - (uint64_t)(rotl32(w, 7) & 0xFFFFFF80u);
    return (uint32_t)(r11 + (uint64_t)tab);
}

static void hook_32f24(ppu_context* ctx, ppu_hook_body body)
{
    if (PPSN_UNLIKELY(!(g_first & 2u))) first_call(F_32F24, ctx);
    bump(g_calls[F_32F24]);
    const ppu_mm m = ppu_mm_take();
    const uint64_t r1 = ctx->gpr[1], r2 = ctx->gpr[2], r3 = ctx->gpr[3];
    const uint32_t fb = (uint32_t)(r1 - 0x90u);                  /* this frame; func_0038ABF8's is 0x80 below it */
    const uint32_t lo = fb - 0x80u, size = 0x128u;
    if (PPSN_UNLIKELY(!in(m, lo, size))) { decline(ctx, body, F_32F24, D_STACK); return; }
    const uint32_t a_cnt = (uint32_t)(r3 + 0x66C), a_idx = (uint32_t)(r3 + 0x610);
    if (PPSN_UNLIKELY(hit(a_cnt, 1, lo, size) || hit(a_idx, 1, lo, size))) { decline(ctx, body, F_32F24, D_ALIAS); return; }
    if (rd8(m, a_cnt) == 0) { decline(ctx, body, F_32F24, D_COUNT0); return; }
    const int32_t idx = (int32_t)(int8_t)rd8(m, a_idx);
    const uint32_t r4 = (uint32_t)(r3 + 0x610);                  /* the token's address, also r4 on return */
    if (idx == -1) {                                             /* no token: done */
        const uint32_t ea[5] = { fb, fb + 0xA0u, fb + 0x78u, fb + 0x80u, fb + 0x88u };
        const uint64_t v[5] = { r1, ctx->lr, ctx->gpr[29], ctx->gpr[30], ctx->gpr[31] };
        st_run<5>(m, ea, v, fb, fb + 0xA0u);
        wr8(m, r3 + 0x66C, 0);
        ctx->gpr[3] = 2; ctx->gpr[4] = r4;
        tick(F_32F24);
        return;
    }
    if (!toc_folded(r2, 34)) {                                   /* the TOC entry is a load: it must not meet the frame */
        if (hit((uint32_t)(r2 - 0x7F78), 4, lo, size)) { decline(ctx, body, F_32F24, D_ALIAS); return; }
    }
    const uint32_t r30 = toc_ld32(m, r2, -0x7F78, 34, 0x009A75F8u);
    const uint32_t a_tab = (uint32_t)((uint64_t)r30 - 0x7F60u);
    if (PPSN_UNLIKELY(hit(a_tab, 4, lo, size))) { decline(ctx, body, F_32F24, D_ALIAS); return; }
    const uint32_t obj2 = slot_to_object(rd32(m, a_tab), idx);
    {
        const uint32_t ea[7] = { fb, fb + 0xA0u, fb + 0x78u, fb + 0x80u, fb + 0x88u, fb - 0x80u, fb + 0x10u };
        const uint64_t v[7] = { r1, ctx->lr, ctx->gpr[29], ctx->gpr[30], ctx->gpr[31], (uint64_t)(r1 - 0x90u), 0x00032FFCull };
        st_run<7>(m, ea, v, fb - 0x80u, fb + 0xA0u);
    }
    Row o;
    abf8_eval(m, obj2, r4, o);
    bump(g_abf8_out[o.early ? 0 : o.result ? 1 : 2]);
    abf8_commit(ctx, o, r4);
    if (o.result) { wr8(m, r3 + 0x66C, 0); ctx->gpr[3] = 2; } else ctx->gpr[3] = 1;   /* r4 stays what func_0038ABF8 left: its r4 is reloaded after the call */
    tick(F_32F24);
}

/* ---- func_00323D8C ------------------------------------------------------------------------------------------------ */
static void hook_323d8c(ppu_context* ctx, ppu_hook_body body)
{
    if (PPSN_UNLIKELY(!(g_first & 4u))) first_call(F_323D8C, ctx);
    bump(g_calls[F_323D8C]);
    const ppu_mm m = ppu_mm_take();
    const uint64_t r1 = ctx->gpr[1], r2 = ctx->gpr[2], r3 = ctx->gpr[3];
    const uint32_t fa = (uint32_t)(r1 - 0xA0u), fb = fa - 0x90u, fc = fb - 0x80u;   /* the three frames, top to bottom */
    const uint32_t lo = fc, size = 0x1C8u;                                           /* [r1 - 0x1B0, r1 + 0x18) */
    if (PPSN_UNLIKELY(!in(m, lo, size))) { decline(ctx, body, F_323D8C, D_STACK); return; }
    const uint32_t a_1d8 = (uint32_t)(r3 + 0x1D8), a_190 = (uint32_t)(r3 + 0x190);
    if (PPSN_UNLIKELY(hit(a_1d8, 4, lo, size) || hit(a_190, 4, lo, size))) { decline(ctx, body, F_323D8C, D_ALIAS); return; }
    if ((int32_t)rd32(m, a_1d8) != 0) { decline(ctx, body, F_323D8C, D_VIRT); return; }
    const uint32_t P = rd32(m, a_190);                                              /* the job: func_00032F24's r3 */
    if ((int32_t)P == 0) { decline(ctx, body, F_323D8C, D_VIRT); return; }
    const uint32_t a_cnt = (uint32_t)(P + 0x66Cu), a_idx = (uint32_t)(P + 0x610u);
    if (PPSN_UNLIKELY(hit(a_cnt, 1, lo, size) || hit(a_idx, 1, lo, size))) { decline(ctx, body, F_323D8C, D_ALIAS); return; }
    if (rd8(m, a_cnt) == 0) { decline(ctx, body, F_323D8C, D_COUNT0); return; }
    const int32_t idx = (int32_t)(int8_t)rd8(m, a_idx);
    if (idx == -1) { decline(ctx, body, F_323D8C, D_DONE); return; }
    if (!toc_folded(r2, 34)) {
        if (hit((uint32_t)(r2 - 0x7F78), 4, lo, size)) { decline(ctx, body, F_323D8C, D_ALIAS); return; }
    }
    const uint32_t r30 = toc_ld32(m, r2, -0x7F78, 34, 0x009A75F8u);
    const uint32_t a_tab = (uint32_t)((uint64_t)r30 - 0x7F60u);
    if (PPSN_UNLIKELY(hit(a_tab, 4, lo, size))) { decline(ctx, body, F_323D8C, D_ALIAS); return; }
    const uint32_t obj2 = slot_to_object(rd32(m, a_tab), idx);
    const uint32_t r4 = (uint32_t)(P + 0x610u);
    {   /* func_00323D8C's frame, func_00032F24's (its callee-saves are the values 323D8C leaves in the context:
         * r29 / r30 its own, r31 = the entity), func_0038ABF8's */
        const uint32_t ea[13] = { fa, fa + 0x78u, fa + 0xB0u, fa + 0x80u, fa + 0x98u, fa + 0x88u,
                                  fb, fb + 0xA0u, fb + 0x78u, fb + 0x80u, fb + 0x88u,
                                  fc, fc + 0x90u };
        const uint64_t v[13] = { r1, ctx->gpr[27], ctx->lr, ctx->gpr[28], ctx->gpr[31], ctx->gpr[29],
                                 (uint64_t)(r1 - 0xA0u), 0x00323E28ull, ctx->gpr[29], ctx->gpr[30], r3,
                                 (uint64_t)(r1 - 0xA0u - 0x90u), 0x00032FFCull };
        st_run<13>(m, ea, v, fc, fa + 0xB0u);
    }
    Row o;
    abf8_eval(m, obj2, r4, o);
    if (o.result) { decline(ctx, body, F_323D8C, D_DONE); return; }   /* 2 = done: the completion calls are the lifted body's */
    abf8_commit(ctx, o, r4);
    ctx->gpr[3] = 1;                                                  /* r4: func_0038ABF8's, which func_00032F24 passes on */
    bump(g_abf8_out[o.early ? 0 : 2]);
    tick(F_323D8C);
}

/* ---- func_0029A8EC ------------------------------------------------------------------------------------------------ */
/* The drain loop re-walks the pending list until it is empty, so with nothing finished it only reads.  This runs the
 * walk natively, with no stores at all, until an entry needs the lifted body's work (a token of slot -1, or a finished
 * one) or the list is empty, and then hands the call to the lifted body from its entry (the head of the list again).
 * The lifted passes it replaces wrote only a stack cursor and the cursor chain, both pushed and popped each pass. */
static void idle_scan(ppu_context* ctx)
{
    const ppu_mm m = ppu_mm_take();
    const uint64_t r2 = ctx->gpr[2], obj = ctx->gpr[3];
    const uint32_t head_ea = (uint32_t)(obj + 0x40144ull);
    uint32_t node = rd32(m, head_ea);
    if ((int32_t)node == 0) return;                                  /* nothing pending: the lifted body returns at once */
    const uint32_t r30 = toc_ld32(m, r2, -0x7BEC, 261, 0x009B0C78u);
    const uint32_t a_tab = (uint32_t)((uint64_t)r30 - 0x7FC0u);
    uint32_t passes = 0, nodes = 0;
    for (;;) {
        const uint32_t tab = rd32(m, a_tab);
        bool ready = false;
        while ((int32_t)node != 0) {
            const uint32_t tok = (uint32_t)(node + 0x18u);
            const int32_t idx = (int32_t)(int8_t)rd8(m, tok);
            if (idx == -1) { ready = true; break; }
            Row o;
            abf8_eval(m, slot_to_object(tab, idx), tok, o);
            nodes++;
            if (o.result) { ready = true; break; }
            node = rd32(m, (uint32_t)(node + 0x20u));
        }
        if (ready) break;
        passes++;
        if (g_idle_sleep_us && passes >= g_idle_spin) {
            struct timespec ts; ts.tv_sec = 0; ts.tv_nsec = (long)g_idle_sleep_us * 1000L;
            nanosleep(&ts, 0);
            bump(g_drain_idle_sleeps);
        }
        node = rd32(m, head_ea);
        if ((int32_t)node == 0) break;                               /* drained meanwhile */
    }
    bump_n(g_drain_idle_passes, passes);
    bump_n(g_drain_nodes, nodes);
    if (passes) bump(g_drain_idle_calls);
}

static void hook_29a8ec(ppu_context* ctx, ppu_hook_body body)
{
    if (PPSN_UNLIKELY(!(g_first & 8u))) first_call(F_29A8EC, ctx);
    bump(g_calls[F_29A8EC]);
    idle_scan(ctx);
    tick(F_29A8EC);
    ppu_hook_call(ctx, body);
}

/* ---- log, switches ------------------------------------------------------------------------------------------------- */
static ppu_hook_fn const kHook[NF] = { hook_abf8, hook_32f24, hook_323d8c, hook_29a8ec };

static void first_call(int f, const ppu_context* ctx)
{
    if (__atomic_fetch_or(&g_first, 1u << f, __ATOMIC_RELAXED) & (1u << f)) return;
    fprintf(stderr, "[scan-native] first call %s: native hook live (lr=0x%08X r1=0x%08X r3=0x%08X r4=0x%08X)\n", kName[f],
            (uint32_t)ctx->lr, (uint32_t)ctx->gpr[1], (uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4]);
}

static void report(int force)
{
    const unsigned long long now = ps3_qpc_us();
    if (!force && (g_log_us == 0 || now < g_next_us)) return;
    g_next_us = now + g_log_us;
    char d[400]; int p = 0;
    for (int f = 0; f < 3; f++) {
        uint64_t sum = 0; for (int w = 0; w < ND; w++) sum += ld(g_decl[f][w]);
        if (sum && p < (int)sizeof d - 120) {
            p += snprintf(d + p, sizeof d - p, " %s:", kName[f] + 5);
            for (int w = 0; w < ND; w++) if (ld(g_decl[f][w]) && p < (int)sizeof d - 60) p += snprintf(d + p, sizeof d - p, " %s %llu", kWhy[w], (unsigned long long)ld(g_decl[f][w]));
        }
    }
    if (!p) snprintf(d, sizeof d, " none");
    fprintf(stderr, "[scan-native] t=%llus abf8 %llu native (early %llu, done %llu, wait %llu) | 32f24 %llu of %llu | 323d8c %llu of %llu | "
            "29a8ec %llu calls, idle %llu passes in %llu calls, %llu nodes, %llu sleeps | declined:%s\n",
            (now - g_t0_us) / 1000000ull, (unsigned long long)native_of(F_ABF8), (unsigned long long)ld(g_abf8_out[0]),
            (unsigned long long)ld(g_abf8_out[1]), (unsigned long long)ld(g_abf8_out[2]),
            (unsigned long long)native_of(F_32F24), (unsigned long long)ld(g_calls[F_32F24]),
            (unsigned long long)native_of(F_323D8C), (unsigned long long)ld(g_calls[F_323D8C]),
            (unsigned long long)ld(g_calls[F_29A8EC]), (unsigned long long)ld(g_drain_idle_passes),
            (unsigned long long)ld(g_drain_idle_calls), (unsigned long long)ld(g_drain_nodes),
            (unsigned long long)ld(g_drain_idle_sleeps), d);
}

static inline void tick(int f)
{
    if (PPSN_UNLIKELY((ld(g_calls[f]) & 0x3FFFu) == 0)) report(0);
}
static inline uint64_t native_of(int f)
{
    uint64_t d = 0;
    if (f != F_29A8EC) for (int w = 0; w < ND; w++) d += ld(g_decl[f][w]);
    return ld(g_calls[f]) - d;
}

} /* namespace ppsn */

/* After the lift's slots are registered and env.txt is applied (ppu_run), before any guest code. */
extern "C" void ppu_scan_native_init(void)
{
    using namespace ppsn;
    static int done = 0;
    if (done++) return;
    const char* e = getenv("PS3_MAIN_SCAN_NATIVE");
    g_t0_us = ps3_qpc_us();
    if (!(e && e[0] == '1')) {
        fprintf(stderr, "[scan-native] off (PS3_MAIN_SCAN_NATIVE is not 1): the lifted job-status scan runs as lifted\n");
        return;
    }
    uint32_t mask = 15;
    if ((e = getenv("PS3_MAIN_SCAN_NATIVE_FUNCS")) && *e) mask = (uint32_t)strtoul(e, 0, 0) & 15u;
    if ((e = getenv("PS3_MAIN_SCAN_NATIVE_LOG")) && *e) g_log_us = (unsigned long long)strtoul(e, 0, 10) * 1000000ull;
    if ((e = getenv("PS3_MAIN_SCAN_IDLE_SLEEP_US")) && *e) g_idle_sleep_us = (uint32_t)strtoul(e, 0, 10);
    if ((e = getenv("PS3_MAIN_SCAN_IDLE_SPIN")) && *e) g_idle_spin = (uint32_t)strtoul(e, 0, 10);
    char list[160]; int p = 0, missing = 0;
    for (int f = 0; f < NF; f++) {
        if (!(mask & (1u << f))) continue;
        if (!ppu_hook_exists(kAddr[f])) { missing++; fprintf(stderr, "[scan-native] %s: this lift has no hook slot (lift with switch/hooks-switch.txt): native off\n", kName[f]); continue; }
        if (ppu_hook_set(kAddr[f], kHook[f])) { g_enabled_mask |= 1u << f; p += snprintf(list + p, sizeof list - p, " %s", kName[f] + 5); }
    }
    fprintf(stderr, "[scan-native] ON (PS3_MAIN_SCAN_NATIVE=1): native bodies for%s%s; idle sleep %u us after %u passes; counters every %llu s\n",
            p ? list : " nothing", missing ? " (some slots missing)" : "", g_idle_sleep_us, g_idle_spin, g_log_us / 1000000ull);
}

/* test access: every counter */
extern "C" void ppu_scan_native_stats(uint64_t out[48])
{
    using namespace ppsn;
    memset(out, 0, 48 * sizeof(uint64_t));
    for (int f = 0; f < NF; f++) { out[f] = ld(g_calls[f]); out[4 + f] = native_of(f); for (int w = 0; w < ND; w++) out[8 + f * 5 + w] = ld(g_decl[f][w]); }
    out[28] = ld(g_abf8_out[0]); out[29] = ld(g_abf8_out[1]); out[30] = ld(g_abf8_out[2]);
    out[31] = ld(g_drain_idle_calls); out[32] = ld(g_drain_idle_passes); out[33] = ld(g_drain_idle_sleeps); out[34] = ld(g_drain_nodes);
}
extern "C" void ppu_scan_native_report(void) { ppsn::report(1); }

#endif /* PPU_SCAN_NATIVE_H */
