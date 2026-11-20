/* test_aud_flt4.c -- replay test of switch/natives/audio/aud_flt4_native.c against the lifted function relocmod_008f4300 0x30.
 *
 * REAL_DISPATCH only: the lifted module (work/port-switch/spu/relocmod_008f4300/spu_recomp.c, x86-64 AVX2, the Switch build's
 * -DSPU_LS_FASTPATH=1 -DSPU_FLOAT_RZ_ONLY=1, run under MXCSR 0xE040) is registered with the engine's own registry (real_dispatch.h:
 * lines of spu_channels.c, cut out verbatim), made resident in a context slot as a GET does, found by the engine's spu_lifted_lookup
 * (which sets code_base), and the native is reached through the engine's own spu_native_entry and its matcher. The reference run
 * is the same dispatch with the native table switched off (PS3_SPU_NATIVE=0's switch). Each case builds a random local store and
 * register file, runs the function twice from the same state and compares the whole 256 KB store, r0, r1, r80..r127 and pc (the
 * volatile r2..r79 are what the native leaves alone, see aud_flt4_native.c).
 *
 * Cases: 1..40 samples, the sample range, the four state words, the four coefficients and the pointer cell placed apart, adjacent,
 * overlapping each other in every combination; every word alignment (misaligned = declined); data from audio range through
 * denormals, -0, Inf/NaN, values at the FLT_MAX edge; coefficients likewise; N = 0 and past the store.
 *
 *   test_aud_flt4 <cases> <seed> [mode]   mode 0 = replay + negative controls; 1 = the native's check run (PS3_NATIVE_AUD=2); 2 = benchmark */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "aud_flt4_native.c"
#include "real_dispatch.h"

void relocmod_008f4300_spu_recomp_register(void);
extern int g_h_stop;
#define RD_LSA 0x10000u
#define RD_SPAN 0x1500u
#define SET_NATIVE(m) rd_native_enable(m)

static uint64_t rs = 88172645463325252ull;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 16); }
static uint32_t rr(uint32_t lo, uint32_t hi) { return lo + rnd() % (hi - lo + 1); }
static int chance(int percent) { return (int)(rnd() % 100) < percent; }
static uint32_t f2u(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static float rfloat(float scale) { const float m = (float)(rnd() & 0xFFFFFF) / 16777216.0f; return (rnd() & 1 ? -m : m) * scale; }
static void put32(uint8_t* ls, uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(ls + a, &v, 4); }

typedef enum { P_AUDIO, P_SPECIAL, P_BIG, P_NPROF } Profile;
static uint32_t data_word(Profile pr)
{
    if (pr == P_AUDIO) return f2u(rfloat(chance(10) ? 0.0001f : 0.7f));
    if (pr == P_BIG) {
        switch (rnd() % 6) {
        case 0: return f2u(rfloat(1e30f));
        case 1: return f2u(rfloat(3e38f));
        case 2: return 0x7F7FFFFFu - (rnd() & 7);
        case 3: return 0xFF7FFFFFu - (rnd() & 7);
        case 4: return f2u(rfloat(1e19f));
        default: return f2u(rfloat(1.0f));
        }
    }
    if (chance(4)) {
        switch (rnd() % 5) {
        case 0: return 0x7F800000u | (rnd() & 0x807FFFFFu);          /* Inf / NaN */
        case 1: return 0x7FFFFFFFu;
        case 2: return 0xFFFFFFFFu;
        case 3: return 0x7F7FFFFFu;
        default: return rnd();
        }
    }
    switch (rnd() % 12) {
    case 0: return 0;
    case 1: return 0x80000000u;
    case 2: return rr(1, 0x7FFFFF);
    case 3: return 0x80000000u | rr(1, 0x7FFFFF);
    case 4: return f2u(1e-30f * (float)(1 + (rnd() & 7)));
    case 5: return 0x00800000u | (rnd() & 0x7FFFFF);
    case 6: return f2u(1.0f);
    case 7: return f2u(-1.0f);
    case 8: return f2u(rfloat(1e-37f));
    case 9: return 0x3F800000u + (rnd() & 3);
    case 10: return f2u(rfloat(4.0f));
    default: return f2u(rfloat(0.5f));
    }
}
static uint32_t coef_word(int kind)
{
    switch (kind) {
    case 0: return f2u(rfloat(1.0f));
    case 1: return f2u(rfloat(0.5f) + 0.25f);
    case 2: return data_word(P_SPECIAL);
    case 3: return data_word(P_BIG);
    default: return f2u(rfloat(2.0f));
    }
}

static struct { uint32_t n, S, C, PP, P; int pr, ck, style; } g_case;

static void make_state(spu_context* ctx)
{
    memset(ctx, 0, sizeof *ctx);
    uint8_t* ls = ctx->ls_store;
    for (uint32_t i = 0; i < SPU_LS_SIZE; i += 4) put32(ls, i, chance(50) ? rnd() : 0x5A5A5A5Au);
    for (int i = 0; i < 128; i++) for (int k = 0; k < 4; k++) ctx->gpr[i]._u32[k] = rnd();
    const Profile pr = chance(55) ? P_AUDIO : chance(60) ? P_SPECIAL : P_BIG;
    const int style = (int)(rnd() % 8);   /* 0..3 apart, 4 the cells inside the sample range, 5 adjacent to it, 6 PP inside the state, 7 state = coefficients */
    uint32_t N = chance(5) ? 0 : chance(20) ? 1 : rr(1, 40);
    if (chance(1)) N = rr(65537, 100000);
    uint32_t P = rr(0x1000, 0x20000) & ~3u;
    uint32_t S = (rr(0x300, 0x3000) & ~3u), C = (rr(0x3100, 0x3F00) & ~3u), PP = (rr(0x4000, 0x5000) & ~3u);
    const uint32_t len = 4 * (N > 100 ? 40 : N);
    if (style == 4) { S = P + 4 * rr(0, len / 4 + 2); C = P + 4 * rr(0, len / 4 + 2); PP = P + 4 * rr(0, len / 4 + 2); }
    if (style == 5) { S = P + len; C = P + len + 16; PP = P + len + 32; }
    if (style == 6) PP = S + 4 * rr(0, 3);
    if (style == 7) C = S;
    if (chance(2)) S += rr(1, 3);                       /* misaligned: declined */
    if (chance(2)) C += rr(1, 3);
    if (chance(2)) PP += rr(1, 3);
    if (chance(2)) P += rr(1, 3);
    if (chance(1)) P = SPU_LS_SIZE - 4 * rr(0, 6);      /* the sample range reaches the end of the store */
    if (chance(1)) S = SPU_LS_SIZE - rr(0, 20);
    if (chance(1)) C = SPU_LS_SIZE - rr(0, 20);
    const int ck = chance(80) ? (int)(rnd() % 2) : (int)(rnd() % 5);
    for (int i = 0; i < 4; i++) if (C + 4 * (uint32_t)i + 4 <= SPU_LS_SIZE) put32(ls, C + 4 * (uint32_t)i, coef_word(ck));
    for (uint32_t k = 0; k < len / 4; k++) if ((uint64_t)P + 4ull * k + 4 <= SPU_LS_SIZE) put32(ls, P + 4 * k, data_word(pr));
    for (int i = 0; i < 4; i++) if (S + 4 * (uint32_t)i + 4 <= SPU_LS_SIZE) put32(ls, S + 4 * (uint32_t)i, data_word(chance(80) ? P_AUDIO : pr));
    if (PP + 4 <= SPU_LS_SIZE) put32(ls, PP, P);        /* the pointer cell is written last: it holds P (unless the cells overlap) */
    ctx->gpr[3]._u32[0] = S; ctx->gpr[4]._u32[0] = C; ctx->gpr[5]._u32[0] = PP; ctx->gpr[6]._u32[0] = N;
    ctx->code_base = RD_LSA;
    ctx->gpr[0]._u32[0] = RD_LSA + 0x9C8u;
    ctx->host_depth = 1;                                /* called, as by the module: SPU_RET only publishes pc */
    rd_kernel_ids(ctx, 100, 0);                         /* the audio SPURS kernel's image id, no resident overlay */
    rd_make_resident(ctx, rd_pick_slot(rnd()), 312, RD_LSA, RD_SPAN, 0x8F4300u);   /* the module resident, as a GET leaves it */
    g_case.n = N; g_case.S = S; g_case.C = C; g_case.PP = PP; g_case.P = P; g_case.pr = (int)pr; g_case.ck = ck; g_case.style = style;
}

static int run(spu_context* c, int native)
{
    SET_NATIVE(native); g_h_stop = 0; c->tramp_fn = 0;
    const unsigned long long before = s_st.native + s_st.cmp;
    const unsigned ran = rd_native_ran();
    spu_lifted_fn f = rd_dispatch(c, RD_LSA + FLT4_ENTRY);          /* spu_lifted_lookup: slot -> spu_lookup(pc - lsa, 312), code_base = lsa */
    if (!f) { fprintf(stderr, "REAL_DISPATCH: spu_lifted_lookup found no function for pc 0x%X\n", RD_LSA + FLT4_ENTRY); abort(); }
    if (c->code_base != RD_LSA) { fprintf(stderr, "REAL_DISPATCH: code_base 0x%X after dispatch\n", c->code_base); abort(); }
    f(c);
    if ((rd_native_ran() != ran) != (s_st.native + s_st.cmp != before)) { fprintf(stderr, "REAL_DISPATCH: the engine's native counter and the native's own disagree\n"); abort(); }
    return rd_native_ran() != ran;
}

static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }

static void bench(unsigned long reps)
{
    spu_context* master = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    spu_context* work = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    static const uint32_t Ns[] = { 64, 256, 1024 };
    for (unsigned q = 0; q < 3; q++) {
        const uint32_t N = Ns[q];
        memset(master, 0, sizeof *master);
        uint8_t* ls = master->ls_store;
        for (uint32_t i = 0; i < SPU_LS_SIZE; i += 4) put32(ls, i, f2u(rfloat(0.5f)));
        const uint32_t P = 0x8000, S = 0x300, C = 0x400, PP = 0x500;
        const float co[4] = { 0.2f, 0.3f, 0.1f, -0.2f };
        for (int i = 0; i < 4; i++) put32(ls, C + 4 * (uint32_t)i, f2u(co[i]));
        for (int i = 0; i < 4; i++) put32(ls, S + 4 * (uint32_t)i, f2u(rfloat(0.1f)));
        put32(ls, PP, P);
        master->gpr[3]._u32[0] = S; master->gpr[4]._u32[0] = C; master->gpr[5]._u32[0] = PP; master->gpr[6]._u32[0] = N;
        master->host_depth = 1; master->code_base = RD_LSA;
        rd_kernel_ids(master, 100, 0); rd_make_resident(master, 0, 312, RD_LSA, RD_SPAN, 0x8F4300u);
        double best[2] = { 1e30, 1e30 };
        for (int mode = 0; mode < 2; mode++)
            for (unsigned long r = 0; r < reps; r++) {
                memcpy(work, master, sizeof *work);
                SET_NATIVE(mode); work->tramp_fn = 0;
                const uint64_t t0 = now_ns();
                relocmod_008f4300_spu_func_00000030(work);
                const double d = (double)(now_ns() - t0);
                if (d < best[mode]) best[mode] = d;
            }
        printf("N %4u samples: lifted best %9.0f ns (%.1f ns/sample) | native best %8.0f ns (%.1f ns/sample) | %.1fx\n",
               N, best[0], best[0] / N, best[1], best[1] / N, best[0] / best[1]);
    }
}

/* Negative controls through the real matcher: the same call with the image match broken (rd_break) must NOT run the native
 * (the engine's counter stays, its miss counter goes up) and must leave what the lifted function leaves. */
static int negative_controls(spu_context* orig, spu_context* ref, spu_context* t, unsigned want)
{
    unsigned done = 0, bad = 0;
    for (unsigned guard = 0; done < want && guard < want * 60; guard++) {
        make_state(orig);
        memcpy(ref, orig, sizeof *orig); memcpy(t, orig, sizeof *orig);
        if (!run(t, 1)) continue;
        done++;
        run(ref, 0);
        for (int v = 0; v < 3; v++) {
            memcpy(t, orig, sizeof *orig);
            SET_NATIVE(1); t->tramp_fn = 0;
            const unsigned ran0 = rd_native_ran(), miss0 = rd_native_misses(FLT4_ENTRY);
            spu_lifted_fn f = rd_dispatch(t, RD_LSA + FLT4_ENTRY);
            rd_break(t, v, 312);
            f(t);
            int diff = memcmp(t->ls_store, ref->ls_store, SPU_LS_SIZE) != 0;
            for (int r = 80; r < 128; r++) diff |= memcmp(&t->gpr[r], &ref->gpr[r], 16) != 0;
            if (rd_native_ran() != ran0 || rd_native_misses(FLT4_ENTRY) != miss0 + 1 || diff) {
                if (bad++ < 5) fprintf(stderr, "NEGATIVE CONTROL FAILED (%s): native ran %u, misses +%u, result %s\n", rd_break_name[v],
                                       rd_native_ran() - ran0, rd_native_misses(FLT4_ENTRY) - miss0, diff ? "differs from the lifted one" : "same");
            }
        }
    }
    printf("negative controls (real matcher, broken image match): %u cases x 3 breaks, FAILED %u\n", done, bad);
    return bad != 0 || done < want / 2;
}

int main(int argc, char** argv)
{
    const unsigned long cases = argc > 1 ? strtoul(argv[1], 0, 0) : 10000;
    rs ^= (argc > 2 ? strtoull(argv[2], 0, 0) : 1) * 0x9E3779B97F4A7C15ull;
    const int mode = argc > 3 ? atoi(argv[3]) : 0;
    _mm_setcsr(0xE040u | 0x1F80u);
    setenv("PS3_NATIVE_AUD_FLT4", mode == 1 ? "2" : "1", 1);      /* the mode is read from the environment by the native itself (aud_mode_from_env) */
    rd_register_module(312, relocmod_008f4300_spu_recomp_register);          /* relocmods_register.c */
    /* the native registered itself from its constructor (aud_flt4_native.c) into the engine's table */
    if (s_native_n != 1 || s_native[0].image_id != (int)FLT4_IMAGE || s_native[0].addr != FLT4_ENTRY) {
        fprintf(stderr, "REGISTRATION: the native's constructor left %d table entries (want 1: image %u at 0x%X)\n", s_native_n, FLT4_IMAGE, FLT4_ENTRY);
        return 2;
    }
    rd_native_enable(1);
    if (mode == 2) { bench(cases); return 0; }
    spu_context* a = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    spu_context* b = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    unsigned long taken = 0, declined = 0, bad = 0, taken_pr[P_NPROF] = { 0 }, taken_style[8] = { 0 };
    for (unsigned long c = 0; c < cases; c++) {
        make_state(a);
        memcpy(b, a, sizeof *a);
        const unsigned long long cb = s_st.bad;
        run(a, 0);
        const int h = run(b, 1);
        if (h || mode == 1) { taken++; taken_pr[g_case.pr]++; taken_style[g_case.style]++; } else declined++;
        int diff = 0;
        for (int r = 80; r < 128 && !diff; r++) if (memcmp(&a->gpr[r], &b->gpr[r], 16)) diff = r + 1;
        if (!diff && (memcmp(&a->gpr[0], &b->gpr[0], 16) || memcmp(&a->gpr[1], &b->gpr[1], 16))) diff = 1;
        const int lsd = memcmp(a->ls_store, b->ls_store, SPU_LS_SIZE) != 0;
        if (diff || lsd || a->pc != b->pc || s_st.bad != cb) {
            if (bad++ < 6) {
                fprintf(stderr, "case %lu DIFFER: reg %d, store %s, pc %x/%x, hook %d  N %u S %x C %x PP %x P %x profile %d coef %d style %d\n", c, diff - 1,
                        lsd ? "differs" : "same", a->pc, b->pc, h, g_case.n, g_case.S, g_case.C, g_case.PP, g_case.P, g_case.pr, g_case.ck, g_case.style);
                int shown = 0;
                for (uint32_t i = 0; lsd && i < SPU_LS_SIZE && shown < 6; i++)
                    if (a->ls_store[i] != b->ls_store[i]) { fprintf(stderr, "   ls[%05X] lifted %02X native %02X\n", i, a->ls_store[i], b->ls_store[i]); shown++; }
            }
        }
    }
    printf("cases %lu: native took %lu, declined %lu, DIFFER %lu\n", cases, taken, declined, bad);
    printf("taken by data profile: audio %lu, special %lu, big %lu; by style:", taken_pr[P_AUDIO], taken_pr[P_SPECIAL], taken_pr[P_BIG]);
    for (int i = 0; i < 8; i++) printf(" %lu", taken_style[i]);
    printf("\nnative stats: calls %llu native %llu samples %llu; declines: args %llu align %llu range %llu fpcr %llu", s_st.calls, s_st.native, s_st.samples,
           s_st.declined[DECL_ARGS], s_st.declined[DECL_ALIGN], s_st.declined[DECL_RANGE], s_st.declined[DECL_FPCR]);
    if (mode == 1) printf("; check: compared %llu differ %llu", s_st.cmp, s_st.bad);
    printf("\nreal dispatch: native table entries %d, misses %u\n", s_native_n, rd_native_misses(FLT4_ENTRY));
    if (taken == 0) { fprintf(stderr, "REAL_DISPATCH: the native never ran (taken 0 of %lu cases)\n", cases); bad++; }
    {
        const unsigned long long own = mode == 1 ? s_st.cmp : s_st.native;
        if (rd_native_ran() != own || own == 0) { fprintf(stderr, "REAL_DISPATCH: g_spu_native_ran %u, the native's own count %llu\n", rd_native_ran(), own); bad++; }
        printf("g_spu_native_ran %u == native's own %llu\n", rd_native_ran(), own);
    }
    if (cases >= 200 && mode == 0 && taken < cases / 4) { fprintf(stderr, "REAL_DISPATCH: the native ran in only %lu of %lu cases through the engine's matcher\n", taken, cases); bad++; }
    if (mode == 0 && negative_controls(a, b, (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull), 300)) bad++;
    printf("%s\n", bad ? "RESULT: FAIL" : "RESULT: PASS");
    return bad ? 1 : 0;
}
