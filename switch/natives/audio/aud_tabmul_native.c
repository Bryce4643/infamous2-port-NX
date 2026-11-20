/* aud_tabmul_native.c -- inFAMOUS 2 (BCES01143): the table-gain loop of relocmod_008f7300 function 0x2320, natively.
 * Switch build only (switch/natives/audio/); written for this port, not derived from another project.
 *
 * Where it is. relocmod_008f7300 (image 314 in relocmods_register.c; 14 KB, the biggest audio module: 17% of the audio thread's samples in runs 91
 * and 92) has a function 0x2320 whose inner loop (lifted lines 4826..4850 of the run-91 lift, label loc_00002568) was 216 of the function's 237
 * samples: 1.5% of the whole thread, and the function's only hot spot. It walks a buffer of 32-bit integer samples in place and multiplies each by
 * an entry of a gain table whose index steps along a Bresenham line:
 *     (per sample; r8 = the sample's address, r12 / r13 / r15 / r18 / r20 loop constants, r11 the accumulator, r16 the table index, r17 the count)
 *     m = r11 + r12;  up = (int32)r15 > (int32)m;
 *     r16 = r16 + (up ? r18 : r13);   r11 = up ? m : m - r15;
 *     [r8] = fm(csflt([r8], 155), [4 * r16 + r20]);   r8 += 4;  r17 += 1;   while ((int32)r19 > (int32)r17)
 * (csflt: the integer converted to a float, the engine's spu_csflt; fm: spu_fm_lean on word 0: the host multiply under FPCR round-toward-zero +
 * flush-to-zero with the exact lane function above FLT_MAX; the sample is stored by a word insertion.)
 *
 * How. The reverb loops' hand-over (aud_fdn_native.c, aud_allpass_native.c): a hook at the head of the loop body (patch_lifted.py puts
 * `(void)spu_native_entry(ctx, 0x2568u);` after the label) runs up to n - 1 of the n passes left, stopping before the first pass whose addresses it
 * does not take, and returns; the lifted code runs the pass it was about to run (at least the last) and leaves the loop with every temporary the
 * lifted loop leaves. Carried by the native, all four words of each register (the lifted statements are word-wise: the three words that never reach
 * the store are computed too, from the other words of r12 / r13 / r15 / r18, so the state after the loop is the lifted state bit for bit): r8 (+4 a pass),
 * r17 (+1), r11 and r16 (the accumulator and the index, four lanes of the update above). The rest of what the loop writes is written before it is read
 * in each pass (liveness.py; the hash AUD_TABMUL_SHA of the loop's lifted text is checked by the lift step).
 *
 * What it declines (before a pass; nothing of it done): fewer than two passes to go or more than 2^20; the sample word or the table word not word aligned
 * or past the end of the local store; a FPCR other than round-toward-zero + flush-to-zero.
 *
 * PS3_NATIVE_AUD / PS3_NATIVE_AUD_TABMUL: 1 (default) on, 0 off, 2 a check run: the hook runs all n passes on a copy of the local store, the lifted loop
 * runs, and the exit hook (0x2569, only called when g_aud_tabmul_check is set) compares the store and the carried registers. A stats line every 10 s
 * and a line at the first native run. PS3_SPU_NATIVE=0 turns every native off. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "spu_context.h"
#include "spu_helpers.h"
#include "aud_common.h"
#include "aud_float.h"
#include "aud_ops.h"

int spu_native_register(int image_id, uint32_t addr, int (*fn)(spu_context*));

#define TM_IMAGE 314u            /* relocmod_008f7300 in relocmods_register.c (lift_post.py checks it) */
#define TM_LOOP  0x2568u         /* the loop body's label */
#define TM_EXIT  0x2569u         /* not a code address: the key of the check run's hook after the loop */
#define TM_MAXN  0x100000u
#define AUD_TABMUL_SHA "f3b1b08ba374c9ed"    /* blocktool.py digest of the loop body's lifted text, compared by patch_lifted.py */

enum { DECL_PASSES = 0, DECL_ADDR, DECL_FPCR, DECL_STOP, DECL_N };
typedef struct { unsigned long long calls, native, passes, declined[DECL_N], cmp, bad, unver; } Stat;
static Stat s_st;
static int s_mode = -1;
static AudLog s_log;
int g_aud_tabmul_check;                    /* 1 in the check run: the exit hook is only called then */
#define ADD(f, n) __atomic_fetch_add(&(f), (n), __ATOMIC_RELAXED)

static void stats(unsigned long long n)
{
    fprintf(stderr, "[aud-tabmul] 10s stats: %llu calls: native %llu (passes %llu), declined %llu (passes %llu, address %llu, fpcr %llu), stopped early %llu", n, s_st.native,
            s_st.passes, s_st.calls - s_st.native, s_st.declined[DECL_PASSES], s_st.declined[DECL_ADDR], s_st.declined[DECL_FPCR], s_st.declined[DECL_STOP]);
    if (s_mode == 2) fprintf(stderr, ", check: compared %llu, differ %llu, unverified %llu", s_st.cmp, s_st.bad, s_st.unver);
    fputc('\n', stderr);
}

static int tm_mode(void)
{
    int m = __atomic_load_n(&s_mode, __ATOMIC_ACQUIRE);
    if (__builtin_expect(m < 0, 0)) {
        m = aud_mode_from_env("TABMUL");
        int unset = -1;
        __atomic_store_n(&g_aud_tabmul_check, m == 2, __ATOMIC_RELEASE);
        if (__atomic_compare_exchange_n(&s_mode, &unset, m, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            fprintf(stderr, "[aud-tabmul] native table-gain loop (image %u at 0x%X): %s\n", TM_IMAGE, TM_LOOP,
                    m == 2 ? "check run against the lifted loop" : m ? "on" : "off");
    }
    return m;
}

#define LS_OK_R(a) (((a) & 3u) == 0 && (a) <= SPU_LS_SIZE - 4u)

typedef struct { uint32_t r8, r17, r11[4], r16[4]; } Carry;

/* up to nmax passes on the store `ls`; the carried registers move on by the passes done (returned) */
static uint32_t tabmul(uint8_t* ls, Carry* c, const uint32_t r12[4], const uint32_t r13[4], const uint32_t r15[4], const uint32_t r18[4], uint32_t r20w, uint32_t nmax)
{
    uint32_t j = 0;
    for (; j < nmax; j++) {
        uint32_t n11[4], n16[4];
        for (int i = 0; i < 4; i++) {
            const uint32_t m = c->r11[i] + r12[i];
            const int up = (int32_t)r15[i] > (int32_t)m;
            n16[i] = c->r16[i] + (up ? r18[i] : r13[i]);
            n11[i] = up ? m : m - r15[i];
        }
        const uint32_t ta = (n16[0] << 2) + r20w;
        if (!LS_OK_R(c->r8) || !LS_OK_R(ta)) break;
        const uint32_t out = aud_fm(aud_csflt(aud_ld32(ls, c->r8), 155), aud_ld32(ls, ta));
        aud_st32(ls, c->r8, out);
        for (int i = 0; i < 4; i++) { c->r11[i] = n11[i]; c->r16[i] = n16[i]; }
        c->r8 += 4; c->r17 += 1;
    }
    return j;
}

static uint32_t lane(const spu_context* c, int r, int i) { return c->gpr[r]._u32[i]; }
static void load4(const spu_context* c, int r, uint32_t v[4]) { for (int i = 0; i < 4; i++) v[i] = lane(c, r, i); }

/* the passes left: the loop runs while (int32) r19 > (int32) r17, after the pass's own increment, and at least once */
static uint32_t passes_left(const spu_context* ctx)
{
    const int32_t e = (int32_t)lane(ctx, 19, 0), a = (int32_t)lane(ctx, 17, 0);
    return e > a && (int64_t)e - a <= 0x7FFFFFFF ? (uint32_t)((int64_t)e - a) : 1u;
}

typedef struct { int valid; uint32_t n, k; Carry c; uint8_t* ls; } Shadow;
static _Thread_local Shadow t_sh;

int aud_tabmul_hook(spu_context* ctx)
{
    const int m = tm_mode();
    if (!m) return 0;
    const unsigned long long call = __atomic_add_fetch(&s_st.calls, 1, __ATOMIC_RELAXED);
    if (aud_stats_due(&s_log, call)) stats(call);
    if (m == 2 && t_sh.valid) return 0;                            /* (the lifted loop calls the hook at every pass: record once) */
    if (!aud_fp_ok()) { ADD(s_st.declined[DECL_FPCR], 1); return 0; }
    const uint32_t n = passes_left(ctx);
    if (n < (m == 2 ? 1u : 2u) || n > TM_MAXN) { ADD(s_st.declined[DECL_PASSES], 1); return 0; }
    uint32_t r12[4], r13[4], r15[4], r18[4];
    load4(ctx, 12, r12); load4(ctx, 13, r13); load4(ctx, 15, r15); load4(ctx, 18, r18);
    Carry c;
    c.r8 = lane(ctx, 8, 0); c.r17 = lane(ctx, 17, 0);
    load4(ctx, 11, c.r11); load4(ctx, 16, c.r16);
    uint8_t* const ls = SPU_LS_BASE(ctx);
    if (m == 2) {                                                  /* run all n passes on a copy; the exit hook compares */
        if (!t_sh.ls && !(t_sh.ls = (uint8_t*)malloc(SPU_LS_SIZE))) return 0;
        memcpy(t_sh.ls, ls, SPU_LS_SIZE);
        t_sh.k = tabmul(t_sh.ls, &c, r12, r13, r15, r18, lane(ctx, 20, 0), n);
        t_sh.valid = 1; t_sh.n = n; t_sh.c = c;
        return 0;
    }
    const uint32_t k = tabmul(ls, &c, r12, r13, r15, r18, lane(ctx, 20, 0), n - 1u);
    if (!k) { ADD(s_st.declined[DECL_ADDR], 1); return 0; }
    if (k < n - 1u) ADD(s_st.declined[DECL_STOP], 1);
    for (int i = 0; i < 4; i++) {
        ctx->gpr[8]._u32[i] += 4u * k; ctx->gpr[17]._u32[i] += k;
        ctx->gpr[11]._u32[i] = c.r11[i]; ctx->gpr[16]._u32[i] = c.r16[i];
    }
    ADD(s_st.native, 1);
    ADD(s_st.passes, k);
    if (aud_first_run(&s_log)) fprintf(stderr, "[aud-tabmul] first native run: %u of %u passes\n", k, n);
    return 1;
}

int aud_tabmul_exit(spu_context* ctx)
{
    if (tm_mode() != 2 || !t_sh.valid) return 0;
    t_sh.valid = 0;
    if (t_sh.k != t_sh.n) { ADD(s_st.unver, 1); return 0; }
    int bad = lane(ctx, 8, 0) != t_sh.c.r8 || lane(ctx, 17, 0) != t_sh.c.r17;
    for (int i = 0; i < 4; i++) bad |= lane(ctx, 11, i) != t_sh.c.r11[i] || lane(ctx, 16, i) != t_sh.c.r16[i];
    const int ls_bad = memcmp(SPU_LS_BASE(ctx), t_sh.ls, SPU_LS_SIZE) != 0;
    ADD(s_st.cmp, 1);
    if (aud_first_run(&s_log)) fprintf(stderr, "[aud-tabmul] first check run: native and lifted loop compared (%u passes)\n", t_sh.n);
    if (bad || ls_bad) {
        const unsigned long long nb = __atomic_add_fetch(&s_st.bad, 1, __ATOMIC_RELAXED);
        if (nb <= 12) fprintf(stderr, "[aud-tabmul] check DIFFER #%llu (%u passes): registers %s, local store %s\n", nb, t_sh.n, bad ? "differ" : "same", ls_bad ? "differs" : "same");
    }
    return 0;
}

__attribute__((constructor)) static void aud_tabmul_register(void)
{
    spu_native_register((int)TM_IMAGE, TM_LOOP, aud_tabmul_hook);
    spu_native_register((int)TM_IMAGE, TM_EXIT, aud_tabmul_exit);
}
