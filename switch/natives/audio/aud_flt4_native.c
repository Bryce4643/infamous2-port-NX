/* aud_flt4_native.c -- inFAMOUS 2 (BCES01143): the symmetric four-state filter of relocmod_008f4300, natively.
 * Switch build only (switch/natives/audio/); written for this port, not derived from another project.
 *
 * Where it is. relocmod_008f4300 (image 312 in relocmods_register.c; a 2 KB relocatable module the audio SPURS thread streams in)
 * has a small leaf, function 0x30, called twice in a row from its main function 0x818 (and the same pair from 0xAE0 and 0xD70,
 * each once more in the module's other entry points): 1.2% of the audio thread's samples in runs 91 and 92 (173 of 14,000) plus
 * its share of the float slow paths (spu__ln_fma_slow called from it: 10 of the samples that name a caller).
 *
 * What it does (read off the lifted function; checked bit for bit against it by the replay tests, switch/natives/audio/test/):
 *     r3 = S   four state words s0 s1 s2 s3 at S, S+4, S+8, S+12
 *     r4 = C   four coefficient words c0 c1 c2 c3 at C, C+4, C+8, C+12
 *     r5 = PP  the address of a word holding the sample pointer P (the filter walks the samples by that pointer)
 *     r6 = N   the number of samples
 * for each of the N words at P, P+4, ... (in place; the loop is `while (P < P + 4N)` in unsigned 32-bit arithmetic):
 *     x = [P];  t = fa(x, s1);  u = fm(c0, t);  v = fma(c1, s0, u);  v = fma(c3, s3, v);  y = fma(c2, s2, v);  [P] = y;
 *     s1 = s0;  s0 = x;  s3 = s2;  s2 = y;  P += 4
 * then s0 s1 s2 s3 go back to S, S+4, S+8, S+12 and P to [PP] (in that order; also when N = 0). All loads of the parameters come before
 * the first store, so the sample range may overlap the state, the coefficients and the pointer cell without changing the order of
 * anything: the native does the same word loads and stores in the same order as the lifted function (whose quadword
 * read-modify-write stores are word stores for word-aligned addresses) and needs no assumption about overlaps.
 * The function writes only r2..r52 (the SPU ABI's volatile registers) and no local store word but those above; r0, r1 and
 * r80.. are not touched. The call sites (0x818 twice, 0xAE0 once, 0xD70 once, and the standalone chunks of the same code) read no
 * volatile register after the return (the flow check in the test notes: afterall.py reports only reads of r7 that are a later
 * call's possible fifth argument), so the native leaves r2..r52 alone, as the biquad native does.
 *
 * What it declines (before writing anything; the lifted function then runs): N = 0 or above 65536; S, C, PP or P not word
 * aligned, or a word of them (or of the sample range) past the end of the local store (the lifted loads wrap within the 256 KB);
 * a FPCR other than round-toward-zero + flush-to-zero.
 *
 * PS3_NATIVE_AUD / PS3_NATIVE_AUD_FLT4: 1 (default) on, 0 off, 2 a check run: the call runs on a copy of the local store, then the
 * lifted function runs on the real one and the stores are compared whole; the lifted result stays. PS3_SPU_NATIVE=0 turns every
 * native off. A stats line every 10 s (calls, native, declines by reason, samples, check counts) and a line at the first native run. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aud_common.h"
#include "aud_float.h"

int spu_native_register(int image_id, uint32_t addr, int (*fn)(spu_context*));
void relocmod_008f4300_spu_func_00000030(spu_context* ctx);          /* the lifted function (the check run calls it) */

#define FLT4_IMAGE 312u          /* relocmod_008f4300 in relocmods_register.c (lift_post.py checks it) */
#define FLT4_ENTRY 0x30u
#define FLT4_MAXN  65536u

enum { DECL_NONE = -1, DECL_ARGS = 0, DECL_ALIGN, DECL_RANGE, DECL_FPCR, DECL_N };
typedef struct { unsigned long long calls, native, samples, declined[DECL_N], cmp, bad; } Stat;
static Stat s_st;
static int s_mode = -1;
static AudLog s_log;
#define ADD(f, n) __atomic_fetch_add(&(f), (n), __ATOMIC_RELAXED)

/* the filter on the store `ls`: 1 = done, 0 = declined (nothing written; *why says why) */
static int flt4_core(uint8_t* ls, uint32_t S, uint32_t C, uint32_t PP, uint32_t N, int* why, uint32_t* nsamples)
{
    *nsamples = 0;
    if (!N || N > FLT4_MAXN) { *why = DECL_ARGS; return 0; }
    if (S > SPU_LS_SIZE - 16u || C > SPU_LS_SIZE - 16u || PP > SPU_LS_SIZE - 4u) { *why = DECL_RANGE; return 0; }
    if ((S | C | PP) & 3u) { *why = DECL_ALIGN; return 0; }
    uint32_t P = aud_ld32(ls, PP);
    if (P & 3u) { *why = DECL_ALIGN; return 0; }
    if ((uint64_t)P + 4ull * N > SPU_LS_SIZE) { *why = DECL_RANGE; return 0; }
    const uint32_t c0 = aud_ld32(ls, C), c1 = aud_ld32(ls, C + 4), c2 = aud_ld32(ls, C + 8), c3 = aud_ld32(ls, C + 12);
    uint32_t s0 = aud_ld32(ls, S), s1 = aud_ld32(ls, S + 4), s2 = aud_ld32(ls, S + 8), s3 = aud_ld32(ls, S + 12);
    for (uint32_t k = 0; k < N; k++, P += 4) {
        const uint32_t x = aud_ld32(ls, P);
        const uint32_t t = aud_fa(x, s1);
        uint32_t v = aud_fma(c1, s0, aud_fm(c0, t));
        v = aud_fma(c3, s3, v);
        const uint32_t y = aud_fma(c2, s2, v);
        aud_st32(ls, P, y);
        s1 = s0; s0 = x; s3 = s2; s2 = y;
    }
    aud_st32(ls, S, s0); aud_st32(ls, S + 4, s1); aud_st32(ls, S + 8, s2); aud_st32(ls, S + 12, s3);
    aud_st32(ls, PP, P);
    *nsamples = N;
    return 1;
}

static void stats(unsigned long long n)
{
    fprintf(stderr, "[aud-flt4] 10s stats: %llu calls: native %llu (samples %llu), declined %llu (args %llu, align %llu, range %llu, fpcr %llu)", n,
            s_st.native, s_st.samples, s_st.calls - s_st.native, s_st.declined[DECL_ARGS], s_st.declined[DECL_ALIGN],
            s_st.declined[DECL_RANGE], s_st.declined[DECL_FPCR]);
    if (s_mode == 2) fprintf(stderr, ", check: compared %llu, differ %llu", s_st.cmp, s_st.bad);
    fputc('\n', stderr);
}

static _Thread_local int t_in_check;
static _Thread_local uint8_t* t_ls;

int aud_flt4_hook(spu_context* ctx)
{
    int m = __atomic_load_n(&s_mode, __ATOMIC_ACQUIRE);
    if (__builtin_expect(m < 0, 0)) {
        m = aud_mode_from_env("FLT4");
        int unset = -1;
        if (__atomic_compare_exchange_n(&s_mode, &unset, m, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            fprintf(stderr, "[aud-flt4] native four-state filter (image %u at 0x%X): %s\n", FLT4_IMAGE, FLT4_ENTRY,
                    m == 2 ? "check run against the lifted function" : m ? "on" : "off");
    }
    if (!m || t_in_check) return 0;
    const unsigned long long call = __atomic_add_fetch(&s_st.calls, 1, __ATOMIC_RELAXED);
    if (aud_stats_due(&s_log, call)) stats(call);
    if (!aud_fp_ok()) { ADD(s_st.declined[DECL_FPCR], 1); return 0; }
    const u128* r = ctx->gpr;
    const uint32_t S = r[3]._u32[0], C = r[4]._u32[0], PP = r[5]._u32[0], N = r[6]._u32[0];
    int why = DECL_NONE;
    uint32_t ns = 0;
    if (m == 2) {                                             /* the native on a copy, then the lifted function on the real store */
        if (!t_ls && !(t_ls = (uint8_t*)malloc(SPU_LS_SIZE))) return 0;
        memcpy(t_ls, SPU_LS_BASE(ctx), SPU_LS_SIZE);
        if (!flt4_core(t_ls, S, C, PP, N, &why, &ns)) { ADD(s_st.declined[why], 1); return 0; }
        t_in_check = 1;
        relocmod_008f4300_spu_func_00000030(ctx);             /* returns here: its SPU_RET only publishes the link register */
        t_in_check = 0;
        ADD(s_st.cmp, 1);
        if (aud_first_run(&s_log)) fprintf(stderr, "[aud-flt4] first check run: native and lifted function compared (%u samples)\n", N);
        if (memcmp(SPU_LS_BASE(ctx), t_ls, SPU_LS_SIZE)) {
            const unsigned long long nb = __atomic_add_fetch(&s_st.bad, 1, __ATOMIC_RELAXED);
            if (nb <= 12) fprintf(stderr, "[aud-flt4] check DIFFER #%llu: S=%X C=%X PP=%X N=%u: local store differs\n", nb, S, C, PP, N);
        }
        return 1;
    }
    if (!flt4_core(SPU_LS_BASE(ctx), S, C, PP, N, &why, &ns)) { ADD(s_st.declined[why], 1); return 0; }
    ADD(s_st.native, 1);
    ADD(s_st.samples, ns);
    if (aud_first_run(&s_log)) fprintf(stderr, "[aud-flt4] first native run: %u samples\n", ns);
    return 1;
}

__attribute__((constructor)) static void aud_flt4_register(void)
{
    spu_native_register((int)FLT4_IMAGE, FLT4_ENTRY, aud_flt4_hook);
}
