/* job217_native.c -- inFAMOUS 2 (BCES01143): the random number generator of SPU job 217 (jobmod_a8878f357356_e58a0, the job that
 * appears only when enemies are on screen: the village fight of console run 94, +9.4 ms a frame of worker time). Switch build only
 * (switch/natives/); written for this port.
 *
 * What 0x9A78 is. A shuffled-table generator (Bays-Durham) over a linear congruential step x' = x * 1664525 + 1013904223 (mod 2^32;
 * the lifted code builds the 32 x 32 bit product from mpyh / mpyh / mpyu). It has 54 call sites in the job and returns a 30 bit
 * random number in r3 (the callers convert it with csflt and scale it). Its state sits in the job's data area:
 *     0x9E50  the state quad: the LCG state, one word a lane (all four lanes advance alike, only lane 0 is output)
 *     0x9F60  the flag quad: byte 0 is zero until the table has been filled (then bytes 0..12 are 1, 13..15 are 0)
 *     0x9F70  the last output quad: its word 0 picks the next table slot (word & 31)
 *     0x9F80  the table, 32 words (0x9F80..0x9FFF)
 *     0x9FF0  its last quad is also where the seed of the prefill comes from (after the table has been filled: the job reads it back
 *             as the first "last output")
 * First call of a job (flag byte 0 is zero): 8 steps of the LCG on the state, the table filled with the next 32 states, the state
 * quad stored, the flag quad stored, the last-output quad set to the seed rotated by 12 bytes. Every call: slot = (last output word 0)
 * & 31; the result is the table word at that slot, & 0x3FFFFFFF; the table word is replaced by the next state, the last-output quad is
 * the table quad rotated to the slot's word, the state quad is the next state. That is 40 sequential multiply-adds the first call
 * (about 1,500 lifted SPU instructions, 126 of the 1,466 busy samples of the module in the village runs) and a few quad moves after.
 *
 * What it replaces. The hook is at the head of 0x9A78 (natives-switch.txt; switch/natives/enemy/patch_hooks.py puts it into an
 * existing lift). A call the model takes does what the lifted function does: the local store (the five areas above, with the same
 * quad stores, so the other words of every quad are as the lifted code leaves them) and r3 (all four lanes, as the lifted code
 * leaves them). It changes no other register; the lifted function's temporaries r2, r4..r41 are volatile (SPU ABI: r3..r79) and
 * the 54 callers read only r3 after the call (checked in the lifted file); r0, r1 and r80..r127 are untouched. Integer only: no
 * float semantics, no FPCR dependence. It never declines for an input: every address is a constant of the module.
 *
 * PS3_NATIVE_J217: 1 (default) on, 0 off (the lifted code), 2 a check run: the native runs on the real context, the context and
 * the local store are put back, the lifted function runs for real (its result stays), then r0, r1, r3, r80..r127, the whole local
 * store and the call's link state are compared. PS3_SPU_NATIVE=0 turns every native rewrite off.
 * Every 10 s (per SPU thread, read on every 1024th call) the log gets one line: calls, native, declined (bypass: inside a check run), and in a
 * check run compared / differ. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <pthread.h>

#include "spu_context.h"
#include "spu_helpers.h"

int spu_native_register(int image_id, uint32_t addr, int (*fn)(spu_context*));

#define J217_IMAGE 217          /* jobmod_a8878f357356_e58a0 (jobmods_register.c) */
#define J217_PRNG  0x9A78u

#define LCG_A 1664525u          /* 0x0019660D */
#define LCG_C 1013904223u       /* 0x3C6EF35F */

/* ---------------------------------------------------------------------------------- the model */
/* x after n steps of x' = x * A + C, in closed form: x * A^n + C * (A^(n-1) + ... + 1) (mod 2^32). n = 8 (the warm-up) and n = 40 (warm-up
 * plus the 32 table steps) are the two the first call needs; they are computed once, by iterating the step itself. */
static uint32_t s_a8, s_c8, s_a40, s_c40;
static void lcg_consts(void)
{
    uint32_t a = 1, c = 0;                              /* the affine map of n steps: x -> a * x + c */
    for (int n = 1; n <= 40; n++) {
        a = a * LCG_A; c = c * LCG_A + LCG_C;
        if (n == 8) { s_a8 = a; s_c8 = c; }
        if (n == 40) { s_a40 = a; s_c40 = c; }
    }
}

/* the function on (ctx): the registers it changes are r3; the store as the lifted code leaves it */
static void j217_model(spu_context* ctx)
{
    u128 state, last;
    if ((spu_ls_read128(ctx, 0x9F60u)._u32[0] >> 24) == 0) {         /* the table is not filled yet */
        const u128 x0 = spu_ls_read128(ctx, 0x9E50u);
        u128 s8, t;
        for (int l = 0; l < 4; l++) { s8._u32[l] = x0._u32[l] * s_a8 + s_c8; t._u32[l] = x0._u32[l] * s_a40 + s_c40; }
        spu_ls_write128(ctx, 0x9E50u, s8);                              /* (the lifted code stores the warm-up state first, then the final one) */
        /* the table: word k is lane 0 after 8 + k + 1 steps; the 32 words are the 8 quads 0x9F80..0x9FFF whole (nothing of the old
         * contents survives, so the quads are written without reading them) */
        uint32_t w = s8._u32[0];
        for (uint32_t q = 0; q < 8; q++) {
            u128 tq;
            for (int i = 0; i < 4; i++) { w = w * LCG_A + LCG_C; tq._u32[i] = w; }
            spu_ls_write128(ctx, 0x9F80u + 16u * q, tq);
        }
        const u128 seed = spu_ls_read128(ctx, 0x9FF0u);                 /* the table's last quad */
        spu_ls_write128(ctx, 0x9E50u, t);
        u128 flag;
        flag._u32[0] = flag._u32[1] = flag._u32[2] = 0x01010101u; flag._u32[3] = 0x01000000u;
        spu_ls_write128(ctx, 0x9F60u, flag);
        last._u32[0] = seed._u32[3]; last._u32[1] = seed._u32[0]; last._u32[2] = seed._u32[1]; last._u32[3] = seed._u32[2];   /* rotqbyi 12 */
        spu_ls_write128(ctx, 0x9F70u, last);
        state = t;
    } else {
        state = spu_ls_read128(ctx, 0x9E50u);
        last = spu_ls_read128(ctx, 0x9F70u);
    }
    const uint32_t slot = 0x9F80u + 4u * (last._u32[0] & 31u);
    u128 next;
    for (int l = 0; l < 4; l++) next._u32[l] = state._u32[l] * LCG_A + LCG_C;
    u128 tq = spu_ls_read128(ctx, slot);
    const uint32_t rot = (slot >> 2) & 3u;                              /* rotqby by (slot & 15) bytes */
    u128 out, rotq;
    for (int i = 0; i < 4; i++) { rotq._u32[i] = tq._u32[(i + rot) & 3u]; out._u32[i] = rotq._u32[i] & 0x3FFFFFFFu; }
    ctx->gpr[3] = out;
    spu_ls_write128(ctx, 0x9F70u, rotq);
    tq._u32[rot] = next._u32[0];
    spu_ls_write128(ctx, 0x9E50u, next);
    spu_ls_write128(ctx, slot, tq);
}

/* ---------------------------------------------------------------------------------- entry, check run, stats */
/* The counters are per SPU thread (nothing shared is written on a call: five worker threads call this, and a shared counter's cache
 * line would bounce between cores on every call); the line every 10 s is the calling thread's. */
enum { DECL_BYPASS = 0, DECL_N };
static _Thread_local struct { unsigned long long calls, native, declined[DECL_N], cmp, bad_reg, bad_ls, bad_all; } s_st;
static int s_mode = -1;                                    /* PS3_NATIVE_J217 */
static _Thread_local unsigned long long s_next_ns;
static _Thread_local int t_bypass;                         /* the lifted function re-entered by a check run */
static _Thread_local uint8_t* t_ls;                        /* the check run's copy of the store: one a thread */
static pthread_key_t s_key;
static pthread_once_t s_once = PTHREAD_ONCE_INIT;
static int s_key_ok;
static void key_make(void) { s_key_ok = pthread_key_create(&s_key, free) == 0; }

static unsigned long long now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000000000ull + (unsigned long long)ts.tv_nsec;
}

static void stats(void)
{
    fprintf(stderr, "[j217] (this SPU thread) prng 0x%X: calls %llu, native %llu, declined %llu (bypass %llu)", J217_PRNG, s_st.calls, s_st.native,
            s_st.declined[DECL_BYPASS], s_st.declined[DECL_BYPASS]);
    if (s_mode == 2) fprintf(stderr, ", compared %llu, differ %llu (registers %llu, local store %llu)", s_st.cmp, s_st.bad_all, s_st.bad_reg, s_st.bad_ls);
    fputc('\n', stderr);
}

static inline void tick(unsigned long long n)
{
    if (n & 0x3FF) return;                                 /* the clock is read every 1024th call */
    const unsigned long long now = now_ns();
    if (!s_next_ns) { s_next_ns = now + 10000000000ull; return; }
    if (now >= s_next_ns) { s_next_ns = now + 10000000000ull; stats(); }
}

extern void jobmod_a8878f357356_e58a0_spu_func_00009A78(spu_context* ctx);

static int j217_check(spu_context* ctx)
{
    if (!t_ls) {
        pthread_once(&s_once, key_make);
        if (!s_key_ok) return 0;
        uint8_t* b = (uint8_t*)malloc(SPU_LS_SIZE);
        if (!b) return 0;
        if (pthread_setspecific(s_key, b)) { free(b); return 0; }
        t_ls = b;
    }
    u128 g_in[128];
    memcpy(g_in, ctx->gpr, sizeof g_in);
    const uint32_t pc_in = ctx->pc, hd_in = ctx->host_depth;
    uint8_t* const cp = t_ls;
    memcpy(cp, ctx->ls, SPU_LS_SIZE);
    j217_model(ctx);                                       /* the native, on the real context */
    u128 g_nat[128];
    memcpy(g_nat, ctx->gpr, sizeof g_nat);
    static _Thread_local uint8_t* nat_ls;
    if (!nat_ls) nat_ls = (uint8_t*)malloc(SPU_LS_SIZE);   /* kept for the thread's life (check runs only) */
    if (!nat_ls) { memcpy(ctx->gpr, g_in, sizeof g_in); memcpy(ctx->ls, cp, SPU_LS_SIZE); return 0; }
    memcpy(nat_ls, ctx->ls, SPU_LS_SIZE);
    memcpy(ctx->gpr, g_in, sizeof g_in);                   /* the context back, then the lifted function for real */
    memcpy(ctx->ls, cp, SPU_LS_SIZE);
    ctx->pc = pc_in; ctx->host_depth = hd_in;
    const int32_t si = (int32_t)ctx->image_id;
    const uint32_t r0 = ctx->gpr[0]._u32[0];
    t_bypass = 1;
    ctx->host_depth++; jobmod_a8878f357356_e58a0_spu_func_00009A78(ctx); spu_drain_call(ctx, r0); ctx->host_depth--;
    spu_img_restore(ctx, si);
    t_bypass = 0;
    int reg = -1;
    for (int k = 0; k < 128 && reg < 0; k++)
        if ((k < 2 || k == 3 || k >= 80) && memcmp(&ctx->gpr[k], &g_nat[k], 16)) reg = k;
    uint32_t first = 0, bytes = 0;
    for (uint32_t i = 0; i < SPU_LS_SIZE; i += 16) {
        if (!memcmp(ctx->ls + i, nat_ls + i, 16)) continue;
        for (uint32_t k = i; k < i + 16; k++) if (ctx->ls[k] != nat_ls[k]) { if (!bytes) first = k; bytes++; }
    }
    s_st.cmp++;
    if (reg >= 0) s_st.bad_reg++;
    if (bytes) s_st.bad_ls++;
    if (reg >= 0 || bytes) {
        const unsigned long long nb = ++s_st.bad_all;
        if (nb <= 12)
            fprintf(stderr, "[j217] check DIFFER #%llu: register r%d; %u local-store bytes differ (first at 0x%05X: lifted %02X native %02X)\n",
                    nb, reg, bytes, first, bytes ? ctx->ls[first] : 0, bytes ? nat_ls[first] : 0);
    }
    ctx->pc = ctx->gpr[0]._u32[0];
    return 1;
}

static int j217_entry(spu_context* ctx)
{
    if (t_bypass) { s_st.declined[DECL_BYPASS]++; return 0; }
    if (__builtin_expect(__atomic_load_n(&s_mode, __ATOMIC_ACQUIRE) < 0, 0)) {
        const char* e = getenv("PS3_NATIVE_J217");
        const int m = e && e[0] ? (e[0] == '2' ? 2 : e[0] != '0') : 1;
        fprintf(stderr, "[j217] native random number generator (image %d, 0x%X): %s\n", J217_IMAGE, J217_PRNG,
                m == 2 ? "check run against the lifted code" : m ? "on" : "off");
        __atomic_store_n(&s_mode, m, __ATOMIC_RELEASE);
    }
    if (!s_mode) return 0;
    const unsigned long long n = ++s_st.calls;
    tick(n);
    if (s_mode == 2) {
        const int r = j217_check(ctx);
        if (r) s_st.native++;
        return r;
    }
    j217_model(ctx);
    s_st.native++;
    return 1;
}

__attribute__((constructor)) static void j217_register(void)
{
    lcg_consts();
    spu_native_register(J217_IMAGE, J217_PRNG, j217_entry);
}
