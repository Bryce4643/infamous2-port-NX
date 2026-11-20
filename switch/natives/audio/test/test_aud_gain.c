/* test_aud_gain.c -- replay test of switch/natives/audio/aud_gain_native.c against the lifted float block of relocmod_00905b00 (0x1328).
 *
 * The lifted module (work/port-switch/spu/relocmod_00905b00/spu_recomp.c, x86-64 AVX2, the Switch build's -DSPU_LS_FASTPATH=1
 * -DSPU_FLOAT_RZ_ONLY=1, run under MXCSR 0xE040) is registered with the engine's own registry (real_dispatch.h: lines of spu_channels.c, cut
 * out verbatim), made resident in a context slot as a GET does, and its standalone chunk 0x1328 -- the block, with the same two hooks as the
 * merged body of function 0x30 (patch_lifted.py gain-twin; blocktool.py proves the chunk's block and the merged body's are the same text)
 * and a stop at the chunks it jumps to -- is found by the engine's spu_lifted_lookup, which sets code_base. The native is reached through the
 * engine's own spu_native_entry and its matcher, registered by its own constructor. The reference run is the same dispatch with the native
 * table switched off.
 *
 * What is compared after the run: the whole 256 KB store; word 0 of r9, r19, r20, r23 (the live-out registers); every register the block does
 * NOT write, all four words (the native must leave them alone); pc and code_base. Not compared: words 1..3 of the live-out registers and the
 * other 24 registers the block writes -- that is claim B of lanes.py (nothing after the block observes them), checked statically on the lifted C.
 * The inputs have random garbage in words 1..3 of every register (addresses, ints, NaN patterns, exponent 255): the lifted block sends each of
 * those float operations to the exact lane path, the native never sees them; a native that depended on them would differ.
 *
 *   test_aud_gain <cases> <seed> [mode]   mode 0 = replay + negative controls; 1 = the native's check run (PS3_NATIVE_AUD=2); 2 = benchmark */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>

#include "aud_gain_native.c"
#include "real_dispatch.h"

void relocmod_00905b00_spu_recomp_register(void);
extern int g_h_stop;
#define RD_LSA 0x10000u
#define RD_SPAN 0x1E80u
#define SET_NATIVE(m) rd_native_enable(m)

static uint64_t rs = 88172645463325252ull;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 16); }
static int chance(int percent) { return (int)(rnd() % 100) < percent; }
static uint32_t f2u(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static float rfloat(float scale) { const float m = (float)(rnd() & 0xFFFFFF) / 16777216.0f; return (rnd() & 1 ? -m : m) * scale; }

/* the constants the module builds before its loop (lifted lines 1547..1608 of relocmod_00905b00): register -> word */
static const struct { int r; uint32_t w; } k_const[] = {
    { 30, 0x3F3504F3u }, { 31, 0x3F800001u }, { 32, 0x3E990214u }, { 33, 0x3ECCAE10u }, { 34, 0x3F2AAABFu }, { 35, 0x3EDE5BD8u }, { 46, 0x3E9A2097u },
    { 47, 0x32A93728u }, { 48, 0x33A13EF3u }, { 41, 0x3FB8AA3Au }, { 42, 0x32A5705Fu }, { 43, 0x3FB8AA3Bu }, { 49, 0x3F7FFFFFu }, { 50, 0x3F317217u },
    { 38, 0x4300FFFFu }, { 51, 0xB9142E40u }, { 52, 0x3AAE4F6Fu }, { 53, 0xBC08026Du }, { 54, 0x3D2AA0E5u }, { 55, 0xBE2AAA4Fu }, { 56, 0x3EFFFFFDu },
    { 39, 0x7FFFFFFFu }, { 24, 0x80000000u }, { 22, 0x3F800000u }, { 45, 0x7F800000u }, { 64, 0x3F000000u }, { 65, 1u }, { 69, 0x41A00000u },
    { 44, 0x80000000u }, { 60, 4u }, { 40, 0x3F200000u }, { 61, 0x3FA00000u }, { 62, 3u }, { 59, 0xC2FC0000u }, { 72, 0xBF800000u }, { 25, 0u },
    { 63, 0u }, { 70, 0u },
};
#define NCONST ((int)(sizeof k_const / sizeof k_const[0]))
static const int k_livein[] = { 12, 19, 20, 22, 23, 25, 30, 31, 32, 33, 34, 35, 36, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55,
                                56, 57, 58, 59, 60, 61, 62, 63, 64, 65, 66, 67, 69, 70, 71, 72 };
static const int k_written[] = { 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 19, 20, 23, 75, 76, 77, 78, 79, 80, 84, 85, 86, 88 };
static const int k_out[] = { 9, 19, 20, 23 };

static uint32_t special_word(void)
{
    switch (rnd() % 14) {
    case 0: return 0;
    case 1: return 0x80000000u;
    case 2: return 0x7F800000u | (rnd() & 0x807FFFFFu);            /* exponent 255: Inf / NaN on the host, a big number on the SPU */
    case 3: return 0x7F7FFFFFu - (rnd() & 7);
    case 4: return 0xFF7FFFFFu - (rnd() & 7);
    case 5: return rnd() & 0x007FFFFFu;                            /* denormal */
    case 6: return 0x80000000u | (rnd() & 0x007FFFFFu);
    case 7: return f2u(1.0f) + (rnd() & 3);
    case 8: return f2u(rfloat(1e30f));
    case 9: return f2u(rfloat(3e38f));
    case 10: return f2u(rfloat(1e-37f));
    case 11: return 0xFFFFFFFFu;
    case 12: return rnd();
    default: return f2u(rfloat(1e19f));
    }
}

static struct { int style; } g_case;

static void make_state(spu_context* ctx)
{
    memset(ctx, 0, sizeof *ctx);
    uint8_t* ls = ctx->ls_store;
    for (uint32_t i = 0; i < SPU_LS_SIZE; i += 4) { const uint32_t v = chance(50) ? rnd() : 0x5A5A5A5Au; uint32_t b = __builtin_bswap32(v); memcpy(ls + i, &b, 4); }
    /* garbage everywhere (all four words), word 0 chosen below for the registers the block reads */
    for (int i = 0; i < 128; i++) for (int k = 0; k < 4; k++) ctx->gpr[i]._u32[k] = chance(30) ? special_word() : rnd();
    const int style = (int)(rnd() % 6);   /* 0..2 the module's constants, audio-range variables; 3 constants perturbed; 4 variables special; 5 everything random */
    for (int i = 0; i < NCONST; i++) {
        uint32_t w = k_const[i].w;
        if (style == 3 && chance(25)) w = chance(50) ? special_word() : f2u(rfloat(4.0f));
        if (style == 5) w = chance(50) ? special_word() : rnd();
        ctx->gpr[k_const[i].r]._u32[0] = w;
        if (chance(70)) for (int k = 1; k < 4; k++) ctx->gpr[k_const[i].r]._u32[k] = w;     /* real constants are splats: words 1..3 equal word 0 */
    }
    /* the variables: the peak r20 (a max of |samples|), the previous peak r12, the counter r19 (a small integer), the state r23 */
    ctx->gpr[20]._u32[0] = style == 4 ? special_word() : f2u(chance(10) ? 0.0f : fabsf(rfloat(chance(80) ? 1.0f : 8.0f)));
    ctx->gpr[12]._u32[0] = style == 4 ? special_word() : f2u(fabsf(rfloat(chance(80) ? 1.0f : 8.0f)));
    ctx->gpr[19]._u32[0] = style == 4 ? special_word() : chance(80) ? (rnd() % 12) : rnd();
    ctx->gpr[23]._u32[0] = style == 4 ? special_word() : chance(70) ? f2u(-fabsf(rfloat(120.0f))) : f2u(rfloat(2.0f));
    if (style == 5) { ctx->gpr[20]._u32[0] = rnd(); ctx->gpr[12]._u32[0] = rnd(); ctx->gpr[19]._u32[0] = rnd(); ctx->gpr[23]._u32[0] = rnd(); }
    /* r71: the constant quad a double-precision multiply reads as two doubles (words 0,1 and 2,3); the module's is a double near ln 2 / 2^k */
    {
        static const uint64_t dk[] = { 0x3FE62E42FEFA39EFull, 0x3FF0000000000000ull, 0x4000000000000000ull, 0x3F50624DD2F1A9FCull, 0x41D0000000000000ull };
        uint64_t d0 = chance(80) ? dk[rnd() % 5] : ((uint64_t)rnd() << 32 | rnd());
        uint64_t d1 = chance(50) ? d0 : ((uint64_t)rnd() << 32 | rnd());
        ctx->gpr[71]._u32[0] = (uint32_t)(d0 >> 32); ctx->gpr[71]._u32[1] = (uint32_t)d0; ctx->gpr[71]._u32[2] = (uint32_t)(d1 >> 32); ctx->gpr[71]._u32[3] = (uint32_t)d1;
    }
    /* per-channel parameters the function loads before the block (not constants): r36 the counter's reload value (a small integer), r57 and r58 the
     * two smoothing coefficients, r66 a loaded float, r67 a small float (a reciprocal minus one) */
    ctx->gpr[36]._u32[0] = style >= 4 ? (chance(50) ? special_word() : rnd()) : (rnd() % 12);
    ctx->gpr[57]._u32[0] = style >= 4 && chance(50) ? special_word() : f2u(fabsf(rfloat(1.0f)));
    ctx->gpr[58]._u32[0] = style >= 4 && chance(50) ? special_word() : f2u(fabsf(rfloat(1.0f)));
    ctx->gpr[66]._u32[0] = style >= 4 && chance(50) ? special_word() : f2u(fabsf(rfloat(chance(80) ? 2.0f : 40.0f)));
    ctx->gpr[67]._u32[0] = style >= 4 && chance(50) ? special_word() : f2u(rfloat(chance(80) ? 0.5f : 4.0f));
    ctx->gpr[21]._u32[0] = chance(50) ? 0 : (rnd() % 4);        /* the tail of the chunk branches on it */
    ctx->gpr[1]._u32[0] = 0x3E000u;
    ctx->code_base = RD_LSA;
    ctx->gpr[0]._u32[0] = RD_LSA + 0x5C0u;
    ctx->host_depth = 1;
    rd_kernel_ids(ctx, 100, 0);                                  /* the audio SPURS kernel's image id, no resident overlay */
    rd_make_resident(ctx, rd_pick_slot(rnd()), 318, RD_LSA, RD_SPAN, 0x905B00u);   /* the module resident, as a GET leaves it */
    g_case.style = style;
}

static int run(spu_context* c, int native)
{
    SET_NATIVE(native); g_h_stop = 1; c->tramp_fn = 0;
    const unsigned long long before = s_st.native + s_st.cmp;
    const unsigned ran = rd_native_ran();
    spu_lifted_fn f = rd_dispatch(c, RD_LSA + GAIN_ENTRY);       /* spu_lifted_lookup: slot -> spu_lookup(pc - lsa, 318), code_base = lsa */
    if (!f) { fprintf(stderr, "REAL_DISPATCH: spu_lifted_lookup found no function for pc 0x%X\n", RD_LSA + GAIN_ENTRY); abort(); }
    if (c->code_base != RD_LSA) { fprintf(stderr, "REAL_DISPATCH: code_base 0x%X after dispatch\n", c->code_base); abort(); }
    f(c);
    (void)before;
    return rd_native_ran() != ran;
}

/* 1 when a and b agree on everything the native promises */
static int same_result(const spu_context* a, const spu_context* b, int* reg, int with_pc)
{
    static int in_w[128], in_out[128], init;
    if (!init) { for (unsigned i = 0; i < sizeof k_written / sizeof *k_written; i++) in_w[k_written[i]] = 1; for (int i = 0; i < 4; i++) in_out[k_out[i]] = 1; init = 1; }
    for (int r = 0; r < 128; r++) {
        if (in_out[r]) { if (a->gpr[r]._u32[0] != b->gpr[r]._u32[0]) { *reg = r; return 0; } }
        else if (!in_w[r]) { if (memcmp(&a->gpr[r], &b->gpr[r], 16)) { *reg = r; return 0; } }
    }
    if (memcmp(a->ls_store, b->ls_store, SPU_LS_SIZE)) { *reg = -2; return 0; }
    if (with_pc && (a->pc != b->pc || a->code_base != b->code_base)) { *reg = -3; return 0; }
    return 1;
}

static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }

static void bench(unsigned long reps)
{
    spu_context* master = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    spu_context* work = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    for (int variant = 0; variant < 2; variant++) {          /* 0: tidy registers (words 1..3 = word 0, like a splat: the lifted fast path), 1: words 1..3 as the module leaves them */
        make_state(master);
        for (int i = 0; i < NCONST; i++) master->gpr[k_const[i].r]._u32[0] = k_const[i].w;
        master->gpr[20]._u32[0] = f2u(0.37f); master->gpr[12]._u32[0] = f2u(0.2f); master->gpr[19]._u32[0] = 3; master->gpr[23]._u32[0] = f2u(-6.0f);
        for (unsigned i = 0; i < sizeof k_livein / sizeof *k_livein; i++) {
            const int r = k_livein[i];
            if (r == 71) continue;
            for (int k = 1; k < 4; k++) master->gpr[r]._u32[k] = variant == 0 ? master->gpr[r]._u32[0] : (k == 1 ? 0x0003C440u : k == 2 ? 0xFFFFFFFFu : 0x7F800001u);
        }
        master->gpr[71]._u32[0] = 0x3FE62E42u; master->gpr[71]._u32[1] = 0xFEFA39EFu; master->gpr[71]._u32[2] = 0x3FE62E42u; master->gpr[71]._u32[3] = 0xFEFA39EFu;
        double best[2] = { 1e30, 1e30 };
        for (int mode = 0; mode < 2; mode++)
            for (unsigned long r = 0; r < reps; r++) {
                memcpy(work, master, sizeof *work);
                SET_NATIVE(mode); g_h_stop = 1; work->tramp_fn = 0;
                spu_lifted_fn f = rd_dispatch(work, RD_LSA + GAIN_ENTRY);
                const uint64_t t0 = now_ns();
                f(work);
                const double d = (double)(now_ns() - t0);
                if (d < best[mode]) best[mode] = d;
            }
        printf("block, words 1..3 %s: lifted best %7.0f ns | native best %6.0f ns | %.1fx\n", variant ? "garbage (exponent 255 among them: the lifted exact path)" : "tidy (= word 0)", best[0], best[1], best[0] / best[1]);
    }
}

/* Negative controls through the real matcher: the same call with the image match broken (rd_break) must NOT run the native
 * (the engine's counter stays, its miss counter goes up) and must leave what the lifted chunk leaves. */
static int negative_controls(spu_context* orig, spu_context* ref, spu_context* t, unsigned want)
{
    unsigned done = 0, bad = 0;
    for (unsigned guard = 0; done < want && guard < want * 4; guard++) {
        make_state(orig);
        memcpy(ref, orig, sizeof *orig); memcpy(t, orig, sizeof *orig);
        if (!run(t, 1)) continue;
        done++;
        run(ref, 0);
        for (int v = 0; v < 3; v++) {
            memcpy(t, orig, sizeof *orig);
            SET_NATIVE(1); t->tramp_fn = 0; g_h_stop = 1;
            const unsigned ran0 = rd_native_ran(), miss0 = rd_native_misses(GAIN_ENTRY);
            spu_lifted_fn f = rd_dispatch(t, RD_LSA + GAIN_ENTRY);
            rd_break(t, v, 318);
            f(t);
            int reg = 0;
            const int same = same_result(t, ref, &reg, v != 0);          /* (a wrong code_base moves the pc the chunk's jumps publish) */
            if (rd_native_ran() != ran0 || rd_native_misses(GAIN_ENTRY) == miss0 || !same) {
                if (bad++ < 5) fprintf(stderr, "NEGATIVE CONTROL FAILED (%s): native ran %u, misses +%u, result %s\n", rd_break_name[v],
                                       rd_native_ran() - ran0, rd_native_misses(GAIN_ENTRY) - miss0, same ? "same" : "differs from the lifted one");
            }
        }
    }
    printf("negative controls (real matcher, broken image match): %u cases x 3 breaks, FAILED %u\n", done, bad);
    return bad != 0 || done < want / 2;
}


/* mode 3: how much does the exact-quad rule for r71 matter? the native's block with the real r71 against the same block with r71 splatted */
static void probe_r71(unsigned long cases)
{
    spu_context* a = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    unsigned long differ[4] = { 0, 0, 0, 0 }, interesting = 0;
    for (unsigned long c = 0; c < cases; c++) {
        make_state(a);
        uint32_t o1[4], o2[4];
        gain_run(a, o1);
        u128 save = a->gpr[71];
        a->gpr[71] = splat(save._u32[0]);
        gain_run(a, o2);                       /* (gain_run takes r71 whole: a splatted r71 in the context is the mutation) */
        a->gpr[71] = save;
        int any = 0;
        for (int i = 0; i < 4; i++) if (o1[i] != o2[i]) { differ[i]++; any = 1; }
        interesting += any;
    }
    printf("r71 probe: %lu of %lu cases give a different result with r71 splatted (r9 %lu, r19 %lu, r20 %lu, r23 %lu)\n", interesting, cases, differ[0], differ[1], differ[2], differ[3]);
}

int main(int argc, char** argv)
{
    const unsigned long cases = argc > 1 ? strtoul(argv[1], 0, 0) : 10000;
    rs ^= (argc > 2 ? strtoull(argv[2], 0, 0) : 1) * 0x9E3779B97F4A7C15ull;
    const int mode = argc > 3 ? atoi(argv[3]) : 0;
    _mm_setcsr(0xE040u | 0x1F80u);
    setenv("PS3_NATIVE_AUD_GAIN", mode == 1 ? "2" : "1", 1);        /* the mode is read from the environment by the native itself */
    rd_register_module(318, relocmod_00905b00_spu_recomp_register);          /* relocmods_register.c */
    if (s_native_n != 2 || s_native[0].image_id != (int)GAIN_IMAGE || s_native[0].addr != GAIN_ENTRY || s_native[1].image_id != (int)GAIN_IMAGE ||
        s_native[1].addr != GAIN_EXIT) {
        fprintf(stderr, "REGISTRATION: the native's constructor left %d table entries (want 2: image %u at 0x%X and 0x%X)\n", s_native_n, GAIN_IMAGE, GAIN_ENTRY, GAIN_EXIT);
        return 2;
    }
    rd_native_enable(1);
    if (mode == 2) { bench(cases); return 0; }
    if (mode == 3) { probe_r71(cases); return 0; }
    spu_context* a = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    spu_context* b = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    unsigned long taken = 0, declined = 0, bad = 0, by_style[6] = { 0 };
    for (unsigned long c = 0; c < cases; c++) {
        make_state(a);
        memcpy(b, a, sizeof *a);
        const unsigned long long cb = s_st.bad;
        run(a, 0);
        const int h = run(b, 1);
        if (h || mode == 1) { taken++; by_style[g_case.style]++; } else declined++;
        int reg = 0;
        if (!same_result(a, b, &reg, 1) || s_st.bad != cb) {
            if (bad++ < 6) {
                fprintf(stderr, "case %lu DIFFER: reg %d, style %d, hook %d, check-bad %llu\n", c, reg, g_case.style, h, s_st.bad - cb);
                if (reg >= 0) fprintf(stderr, "   r%d word0 lifted %08X native %08X\n", reg, a->gpr[reg]._u32[0], b->gpr[reg]._u32[0]);
            }
        }
    }
    printf("cases %lu: native took %lu, declined %lu, DIFFER %lu\n", cases, taken, declined, bad);
    printf("taken by style:");
    for (int i = 0; i < 6; i++) printf(" %lu", by_style[i]);
    printf("\nnative stats: calls %llu native %llu; declines: fpcr %llu", s_st.calls, s_st.native, s_st.declined[DECL_FPCR]);
    if (mode == 1) printf("; check: compared %llu differ %llu", s_st.cmp, s_st.bad);
    printf("\nreal dispatch: native table entries %d, misses %u\n", s_native_n, rd_native_misses(GAIN_ENTRY));
    if (taken == 0) { fprintf(stderr, "REAL_DISPATCH: the native never ran (taken 0 of %lu cases)\n", cases); bad++; }
    {
        const unsigned long long own = mode == 1 ? 0 : s_st.native;
        if (mode == 0 && (rd_native_ran() != own || own == 0)) { fprintf(stderr, "REAL_DISPATCH: g_spu_native_ran %u, the native's own count %llu\n", rd_native_ran(), own); bad++; }
        if (mode == 0) printf("g_spu_native_ran %u == native's own %llu\n", rd_native_ran(), own);
        if (mode == 1 && (s_st.cmp == 0 || !g_aud_gain_check)) { fprintf(stderr, "check run: compared %llu, g_aud_gain_check %d\n", s_st.cmp, g_aud_gain_check); bad++; }
    }
    if (cases >= 200 && mode == 0 && taken < cases * 9 / 10) { fprintf(stderr, "REAL_DISPATCH: the native ran in only %lu of %lu cases\n", taken, cases); bad++; }
    if (mode == 0 && negative_controls(a, b, (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull), 300)) bad++;
    printf("%s\n", bad ? "RESULT: FAIL" : "RESULT: PASS");
    return bad ? 1 : 0;
}
