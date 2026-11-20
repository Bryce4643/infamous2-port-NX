/* test_aud_bq.c -- replay test of switch/natives/audio/aud_biquad_native.c against the lifted function.
 *
 * The lifted module (work/port-switch/spu/relocmod_00907980/spu_recomp.c, x86-64 AVX2, the Switch build's
 * -DSPU_LS_FASTPATH=1 -DSPU_FLOAT_RZ_ONLY=1, run under MXCSR 0xE040) is the reference, with the native's entry hook put at
 * the head of function 0x30 (patch_lifted.py biquad). Each case builds a random local store and register file, runs the
 * function twice from the same state -- hook declining, hook native -- and compares the whole 256 KB store, the link
 * state (r0, pc) and the callee-saved registers r1 and r80..r127 (the volatile r2..r79 are the part the native leaves
 * alone: the callers read none of them after the return, see aud_biquad_native.c).
 *
 * Cases: 1..6 channels, 0..40 samples, channel strides from 0 (every channel filters the same samples) through
 * overlapping to far apart, the state and the coefficients inside the sample ranges, sample data from audio range to
 * denormals, -0, Inf/NaN patterns and values that overflow, coefficients likewise, misaligned words (declined).
 *
 *   test_aud_bq <cases> <seed> [mode]   mode 0 = replay; 1 = the native's own check run (PS3_NATIVE_AUD=2);
 *                                       2 = benchmark */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "aud_biquad_native.c"

extern int g_h_stop;
/* REAL_DISPATCH: no stub. spu_native_entry, the registry and spu_lifted_lookup are the engine's own lines (real_dispatch.h),
 * the module is registered like relocmods_register.c does and made resident like a GET does, and the lifted function is
 * found and entered the way the runtime finds and enters it (rd_dispatch). */
#include "real_dispatch.h"
void relocmod_00907980_spu_recomp_register(void);
#define RD_LSA 0x10000u
#define RD_SPAN 0x800u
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

static struct { uint32_t n, B, A, P, Q, R, base; int pr, ck, style; } g_case;

static void make_state(spu_context* ctx)
{
    memset(ctx, 0, sizeof *ctx);
    uint8_t* ls = ctx->ls_store;
    for (uint32_t i = 0; i < SPU_LS_SIZE; i += 4) put32(ls, i, chance(50) ? rnd() : 0x5A5A5A5Au);
    for (int i = 0; i < 128; i++) for (int k = 0; k < 4; k++) ctx->gpr[i]._u32[k] = rnd();
    const Profile pr = chance(55) ? P_AUDIO : chance(60) ? P_SPECIAL : P_BIG;
    const int style = (int)(rnd() % 8);        /* 0..3 apart, 4 stride = B, 5 stride < B, 6 stride 0, 7 state/coef inside samples */
    const uint32_t N = chance(30) ? 1 : rr(1, 6), B = chance(10) ? 0 : chance(70) ? rr(1, 24) : rr(1, 40);
    uint32_t A = B + rr(0, 20);
    if (style == 4) A = B; else if (style == 5) A = B ? rr(0, B) : 0; else if (style == 6) A = 0;
    uint32_t base = (rr(0x1000, 0x20000) & ~3u);
    if (chance(2)) base += rr(1, 3);                                    /* misaligned base: declined */
    const uint32_t P = (rr(0x300, 0x3000) & ~15u) + (chance(30) ? rr(0, 15) : 0);
    uint32_t Q = rr(0x3100, 0x3F00) & ~3u, R = rr(0x4000, 0x5000) & ~3u;
    if (style == 7) { Q = base + 4 * rr(0, B + 8) ; R = base + 4 * rr(0, B + 8); Q &= ~3u; R &= ~3u; }
    if (chance(2)) Q += 2;
    if (chance(2)) R += 1;
    if (chance(1)) Q = SPU_LS_SIZE - rr(0, 24);
    if (chance(1)) base = SPU_LS_SIZE - 4 * rr(0, 8);
    /* the descriptor quad at P (aligned down) */
    uint8_t* d = ls + (P & ~15u);
    put32(ls, P & ~15u, base);
    d[12] = (uint8_t)(A >> 8); d[13] = (uint8_t)A; d[14] = (uint8_t)(B >> 8); d[15] = (uint8_t)B;
    const int ck = chance(80) ? (int)(rnd() % 2) : (int)(rnd() % 5);
    for (int i = 0; i < 5; i++) if (Q + 4 * (uint32_t)i + 4 <= SPU_LS_SIZE) put32(ls, Q + 4 * (uint32_t)i, coef_word(ck));
    /* samples, then state (so a sample range holding the state keeps the state values) */
    for (uint32_t i = 0; i < N; i++) {
        const uint32_t start = base + i * A * 4u;
        for (uint32_t k = 0; k < B; k++) if ((uint64_t)start + 4ull * k + 4 <= SPU_LS_SIZE) put32(ls, start + 4 * k, data_word(pr));
    }
    for (uint32_t i = 0; i < N; i++)
        for (uint32_t k = 0; k < 4; k++) if (R + 16 * i + 4 * k + 4 <= SPU_LS_SIZE) put32(ls, R + 16 * i + 4 * k, data_word(chance(80) ? P_AUDIO : pr));
    ctx->gpr[3]._u32[0] = P; ctx->gpr[4]._u32[0] = Q; ctx->gpr[5]._u32[0] = R; ctx->gpr[6]._u32[0] = N;
    if (chance(1)) ctx->gpr[6]._u32[0] = 0;
    ctx->code_base = 0x10000u;
    ctx->gpr[0]._u32[0] = 0x10000u + 0x5C0u;
    ctx->host_depth = 1;                                                /* called, as by the module: SPU_RET only publishes pc */
    rd_kernel_ids(ctx, 100, 0);                                         /* the audio SPURS kernel's image id, no resident overlay */
    rd_make_resident(ctx, rd_pick_slot(rnd()), 319, RD_LSA, RD_SPAN, 0x907980u);   /* the module resident, as a GET leaves it */
    g_case.n = N; g_case.B = B; g_case.A = A; g_case.P = P; g_case.Q = Q; g_case.R = R; g_case.base = base; g_case.pr = (int)pr; g_case.ck = ck; g_case.style = style;
}

static int run(spu_context* c, int native)
{
    SET_NATIVE(native); g_h_stop = 0; c->tramp_fn = 0;
    const unsigned long long before = s_st.native + s_st.cmp;
    const unsigned ran = rd_native_ran();
    spu_lifted_fn f = rd_dispatch(c, RD_LSA + BQ_ENTRY);          /* spu_lifted_lookup: slot -> spu_lookup(pc - lsa, 319), code_base = lsa */
    if (!f) { fprintf(stderr, "REAL_DISPATCH: spu_lifted_lookup found no function for pc 0x%X\n", RD_LSA + BQ_ENTRY); abort(); }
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
    static const uint32_t Bs[] = { 64, 256, 1024 };
    for (unsigned q = 0; q < 3; q++) {
        const uint32_t N = 2, B = Bs[q];
        memset(master, 0, sizeof *master);
        uint8_t* ls = master->ls_store;
        for (uint32_t i = 0; i < SPU_LS_SIZE; i += 4) put32(ls, i, f2u(rfloat(0.5f)));
        const uint32_t base = 0x8000, P = 0x300, Q = 0x400, R = 0x500;
        put32(ls, P, base);
        ls[P + 12] = (uint8_t)((B >> 8)); ls[P + 13] = (uint8_t)B; ls[P + 14] = (uint8_t)(B >> 8); ls[P + 15] = (uint8_t)B;
        const float co[5] = { 0.2f, 0.3f, 0.1f, 0.5f, -0.2f };
        for (int i = 0; i < 5; i++) put32(ls, Q + 4 * (uint32_t)i, f2u(co[i]));
        for (uint32_t i = 0; i < 4 * N; i++) put32(ls, R + 4 * i, f2u(rfloat(0.1f)));
        master->gpr[3]._u32[0] = P; master->gpr[4]._u32[0] = Q; master->gpr[5]._u32[0] = R; master->gpr[6]._u32[0] = N;
        master->host_depth = 1; master->code_base = 0x10000u;
        rd_kernel_ids(master, 100, 0); rd_make_resident(master, 0, 319, RD_LSA, RD_SPAN, 0x907980u);
        /* garbage in the other lanes, as the module's own rotations leave them: the slow paths of the lifted code */
        double best[2] = { 1e30, 1e30 };
        for (int mode = 0; mode < 2; mode++)
            for (unsigned long r = 0; r < reps; r++) {
                memcpy(work, master, sizeof *work);
                SET_NATIVE(mode); work->tramp_fn = 0;
                const uint64_t t0 = now_ns();
                relocmod_00907980_spu_func_00000030(work);
                const double d = (double)(now_ns() - t0);
                if (d < best[mode]) best[mode] = d;
            }
        printf("N %u channels x %4u samples: lifted best %9.0f ns (%.1f ns/sample) | native best %8.0f ns (%.1f ns/sample) | %.1fx\n",
               N, B, best[0], best[0] / (N * B), best[1], best[1] / (N * B), best[0] / best[1]);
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
        if (!run(t, 1)) continue;                                    /* a case the native takes when the match is right */
        done++;
        memcpy(t, orig, sizeof *orig);
        run(ref, 0);
        for (int v = 0; v < 3; v++) {
            memcpy(t, orig, sizeof *orig);
            SET_NATIVE(1); t->tramp_fn = 0;
            const unsigned ran0 = rd_native_ran(), miss0 = rd_native_misses(BQ_ENTRY);
            spu_lifted_fn f = rd_dispatch(t, RD_LSA + BQ_ENTRY);
            rd_break(t, v, 319);
            f(t);
            int diff = memcmp(t->ls_store, ref->ls_store, SPU_LS_SIZE) != 0;
            for (int r = 80; r < 128; r++) diff |= memcmp(&t->gpr[r], &ref->gpr[r], 16) != 0;
            if (rd_native_ran() != ran0 || rd_native_misses(BQ_ENTRY) != miss0 + 1 || diff) {
                if (bad++ < 5) fprintf(stderr, "NEGATIVE CONTROL FAILED (%s): native ran %u, misses +%u, result %s\n", rd_break_name[v],
                                       rd_native_ran() - ran0, rd_native_misses(BQ_ENTRY) - miss0, diff ? "differs from the lifted one" : "same");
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
    setenv("PS3_NATIVE_AUD_BQ", mode == 1 ? "2" : "1", 1);      /* the mode is read from the environment by the native itself (aud_mode_from_env) */
    rd_register_module(319, relocmod_00907980_spu_recomp_register);          /* relocmods_register.c */
    /* the native registered itself from its constructor (aud_biquad_native.c, not excluded any more) into the engine's table */
    if (s_native_n != 1 || s_native[0].image_id != (int)BQ_IMAGE || s_native[0].addr != BQ_ENTRY) {
        fprintf(stderr, "REGISTRATION: the native's constructor left %d table entries (want 1: image %u at 0x%X)\n", s_native_n, BQ_IMAGE, BQ_ENTRY);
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
                fprintf(stderr, "case %lu DIFFER: reg %d, store %s, pc %x/%x, hook %d  N %u B %u A %u P %x Q %x R %x base %x profile %d coef %d style %d\n", c, diff - 1,
                        lsd ? "differs" : "same", a->pc, b->pc, h, g_case.n, g_case.B, g_case.A, g_case.P, g_case.Q, g_case.R, g_case.base, g_case.pr, g_case.ck, g_case.style);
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
    printf("real dispatch: native table entries %d, misses %u\n", s_native_n, rd_native_misses(BQ_ENTRY));
    if (taken == 0) { fprintf(stderr, "REAL_DISPATCH: the native never ran (taken 0 of %lu cases)\n", cases); bad++; }
    {   /* the engine's counter of calls a native took, against the native's own: they must agree and be nonzero */
        const unsigned long long own = mode == 1 ? s_st.cmp : s_st.native;
        if (rd_native_ran() != own || own == 0) { fprintf(stderr, "REAL_DISPATCH: g_spu_native_ran %u, the native's own count %llu\n", rd_native_ran(), own); bad++; }
        printf("g_spu_native_ran %u == native's own %llu\n", rd_native_ran(), own);
    }
    if (cases >= 200 && taken < cases / 4) { fprintf(stderr, "REAL_DISPATCH: the native ran in only %lu of %lu cases through the engine's matcher\n", taken, cases); bad++; }
    if (negative_controls(a, b, (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull), 300)) bad++;
    printf("\n%s\n", bad ? "RESULT: FAIL" : "RESULT: PASS");
    return bad ? 1 : 0;
}
