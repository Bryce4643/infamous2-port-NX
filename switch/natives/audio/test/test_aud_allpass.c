/* test_aud_allpass.c -- replay test of switch/natives/audio/aud_allpass_native.c (the two all-pass loops of relocmod_0090ce80, 0x3428 and 0x3278)
 * against the lifted loops, through the engine's own dispatch code (real_dispatch.h: lines of spu_channels.c, cut out verbatim; the native registered
 * by its own constructor; the module resident in a context slot as a GET leaves it; the standalone chunks 0x3428 / 0x3278 found by spu_lifted_lookup, which
 * sets code_base; stops at the chunks the loops fall into: 0x34B8 / 0x32EC). The reference run is the same dispatch with the native table switched off.
 *
 * Compared after a run: the whole 256 KB store and ALL 128 registers, all four words (the hand-over leaves the lifted code's own last pass to produce
 * every temporary), pc and code_base. Nothing is excused.
 * Cases: 1..60 slots; loop 1: the pair memory, the single words and the coefficient block apart, overlapping each other (the singles inside the pairs, the
 * coefficient on a written word, r14 = r15 ...); loop 2: the word run, P1, P2 apart, overlapping, P1 != P2; misaligned words (declined at that pass), addresses past
 * the end of the store; data from audio range through denormals, -0, Inf/NaN and exponent-255 words (the exact lane path).
 *   test_aud_allpass <cases> <seed> [mode]   mode 0 = replay + negative controls; 1 = the native's check run (PS3_NATIVE_AUD=2); 2 = benchmark */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>

#include "aud_allpass_native.c"
#include "real_dispatch.h"

void relocmod_0090ce80_spu_recomp_register(void);
int g_aud_check;   /* the merged body of 0x16D8 carries the reverb loop native's exit guard too (lift_post.py patches all hooks); this test never runs it */
extern int g_h_stop;
#define RD_LSA 0x10000u
#define RD_SPAN 0x4C00u
#define SET_NATIVE(m) rd_native_enable(m)

static uint64_t rs = 88172645463325252ull;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 16); }
static uint32_t rr(uint32_t lo, uint32_t hi) { return lo + rnd() % (hi - lo + 1); }
static int chance(int percent) { return (int)(rnd() % 100) < percent; }
static uint32_t f2u(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static float rfloat(float scale) { const float m = (float)(rnd() & 0xFFFFFF) / 16777216.0f; return (rnd() & 1 ? -m : m) * scale; }
static void put32(uint8_t* ls, uint32_t a, uint32_t v) { if ((uint64_t)a + 4 > SPU_LS_SIZE) return; v = __builtin_bswap32(v); memcpy(ls + a, &v, 4); }

typedef enum { P_AUDIO, P_SPECIAL, P_BIG, P_NPROF } Profile;
static uint32_t data_word(Profile pr)
{
    if (pr == P_AUDIO) return f2u(rfloat(chance(10) ? 0.0001f : 0.7f));
    if (pr == P_BIG) {
        switch (rnd() % 5) {
        case 0: return f2u(rfloat(1e30f));
        case 1: return f2u(rfloat(3e38f));
        case 2: return 0x7F7FFFFFu - (rnd() & 7);
        case 3: return 0xFF7FFFFFu - (rnd() & 7);
        default: return f2u(rfloat(1.0f));
        }
    }
    if (chance(5)) {
        switch (rnd() % 5) {
        case 0: return 0x7F800000u | (rnd() & 0x807FFFFFu);
        case 1: return 0x7FFFFFFFu;
        case 2: return 0xFFFFFFFFu;
        case 3: return 0x7F7FFFFFu;
        default: return rnd();
        }
    }
    switch (rnd() % 8) {
    case 0: return 0;
    case 1: return 0x80000000u;
    case 2: return rr(1, 0x7FFFFF);
    case 3: return 0x80000000u | rr(1, 0x7FFFFF);
    case 4: return f2u(1.0f);
    case 5: return f2u(-1.0f);
    case 6: return f2u(rfloat(4.0f));
    default: return f2u(rfloat(0.5f));
    }
}

static struct { int loop, style, n; uint32_t a, b, c; } g_case;

/* loop: 0 = loop 1 (0x3428), 1 = loop 2 (0x3278), 2 = loop 3 (0x22C0: loop 1's text in other registers) */
static void make_state(spu_context* ctx, int loop)
{
    memset(ctx, 0, sizeof *ctx);
    uint8_t* ls = ctx->ls_store;
    for (uint32_t i = 0; i < SPU_LS_SIZE; i += 4) put32(ls, i, chance(50) ? rnd() : 0x5A5A5A5Au);
    for (int i = 0; i < 128; i++) for (int k = 0; k < 4; k++) ctx->gpr[i]._u32[k] = chance(30) ? data_word(P_SPECIAL) : rnd();
    const Profile pr = chance(60) ? P_AUDIO : chance(60) ? P_SPECIAL : P_BIG;
    const int style = (int)(rnd() % 7);
    const int n = chance(8) ? 1 : (int)rr(2, 60);
    const uint32_t c0 = chance(70) ? 0 : rr(0, 5);
    if (loop != 1) {
        const int pr_ = loop == 2 ? 18 : 14, sr_ = loop == 2 ? 20 : 15, cr_ = loop == 2 ? 14 : 16, er_ = loop == 2 ? 101 : 17;
        uint32_t r14 = rr(0x4000, 0x20000) & ~3u, r15 = rr(0x24000, 0x2C000) & ~3u, r19 = rr(0x30000, 0x38000) & ~3u;
        if (style == 1) r15 = (r14 + 4u * rr(0, 2u * (uint32_t)n + 2)) & ~3u;          /* the singles inside the pair memory */
        if (style == 2) r15 = r14;
        if (style == 3) r19 = r14 + 4u * rr(0, 2u * (uint32_t)n) - 12u;                /* the coefficient word on a written word */
        if (style == 4) r19 = r15 + 4u * rr(0, (uint32_t)n) - 12u;
        if (style == 5) { r14 = SPU_LS_SIZE - 8u * rr(2, 30); r15 = SPU_LS_SIZE - 4u * rr(2, 30); }   /* near the end of the store */
        if (chance(2)) r14 += rr(1, 3);
        if (chance(2)) r15 += rr(1, 3);
        if (chance(1)) r19 += rr(1, 3);
        for (int k = 0; k < 2 * n + 4; k++) put32(ls, (r14 + 4u * (uint32_t)k) & ~3u, data_word(pr));
        for (int k = 0; k < n + 2; k++) put32(ls, (r15 + 4u * (uint32_t)k) & ~3u, data_word(pr));
        put32(ls, (r19 + 12u) & ~3u, chance(85) ? f2u(rfloat(1.0f)) : data_word(P_SPECIAL));
        ctx->gpr[pr_]._u32[0] = r14; ctx->gpr[sr_]._u32[0] = r15; ctx->gpr[19]._u32[0] = r19;
        ctx->gpr[cr_]._u32[0] = c0; ctx->gpr[er_]._u32[0] = c0 + (uint32_t)n;
        g_case.a = r14; g_case.b = r15; g_case.c = r19;
    } else {
        uint32_t r13 = rr(0x4000, 0x20000) & ~3u, P = rr(0x24000, 0x2C000) & ~3u, r100 = rr(0, 0x1000) & ~3u;
        if (style == 1) P = (r13 + 4u * rr(0, (uint32_t)n)) & ~3u;                     /* P1 inside the word run */
        if (style == 2) P = r13 + 4u * (uint32_t)n - 4u * rr(0, 3);
        if (style == 3) P = r13 - 4u * rr(0, 3);
        if (style == 5) { r13 = SPU_LS_SIZE - 4u * rr(2, 30); P = SPU_LS_SIZE - 4u * rr(3, 10); }
        if (chance(2)) r13 += rr(1, 3);
        if (chance(2)) P += rr(1, 3);
        for (int k = 0; k < n + 2; k++) put32(ls, (r13 + 4u * (uint32_t)k) & ~3u, data_word(pr));
        for (int k = 0; k < 4; k++) put32(ls, (P + 4u * (uint32_t)k) & ~3u, data_word(pr));
        ctx->gpr[13]._u32[0] = r13;
        ctx->gpr[15]._u32[0] = P - r100; ctx->gpr[100]._u32[0] = r100;                 /* P1 = r100 + r15 */
        ctx->gpr[14]._u32[0] = chance(90) ? P : (P + 4u * rr(0, 3));                   /* P2 */
        ctx->gpr[16]._u32[0] = r13 + 4u * (uint32_t)n - (chance(20) ? rr(0, 3) : 0);   /* the end: r16 >u r13 keeps the loop going */
        if (chance(3)) ctx->gpr[16]._u32[0] = r13 - 4u * rr(0, 3);                       /* an end at or below the start: the body runs once */
        g_case.a = r13; g_case.b = P; g_case.c = ctx->gpr[14]._u32[0];
    }
    ctx->code_base = RD_LSA;
    ctx->gpr[0]._u32[0] = RD_LSA + 0x5C0u;
    ctx->host_depth = 1;
    rd_kernel_ids(ctx, 100, 0);                                      /* the audio SPURS kernel's image id, no resident overlay */
    rd_make_resident(ctx, rd_pick_slot(rnd()), 322, RD_LSA, RD_SPAN, 0x90CE80u);   /* the module resident, as a GET leaves it */
    g_case.loop = loop; g_case.style = style; g_case.n = n;
}

static const uint32_t k_entry[3] = { AP_L1, AP_L2, AP_L3 };

static int run(spu_context* c, int native, int loop)
{
    SET_NATIVE(native); g_h_stop = 1; c->tramp_fn = 0;
    const unsigned ran = rd_native_ran();
    spu_lifted_fn f = rd_dispatch(c, RD_LSA + k_entry[loop]);        /* spu_lifted_lookup: slot -> spu_lookup(pc - lsa, 322), code_base = lsa */
    if (!f) { fprintf(stderr, "REAL_DISPATCH: spu_lifted_lookup found no function for pc 0x%X\n", RD_LSA + k_entry[loop]); abort(); }
    if (c->code_base != RD_LSA) { fprintf(stderr, "REAL_DISPATCH: code_base 0x%X after dispatch\n", c->code_base); abort(); }
    f(c);
    return (int)(rd_native_ran() - ran);
}

static int same_result(const spu_context* a, const spu_context* b, int* reg, int with_pc)
{
    for (int r = 0; r < 128; r++)
        if (memcmp(&a->gpr[r], &b->gpr[r], 16)) { *reg = r; return 0; }
    if (memcmp(a->ls_store, b->ls_store, SPU_LS_SIZE)) { *reg = -2; return 0; }
    if (with_pc && (a->pc != b->pc || a->code_base != b->code_base)) { *reg = -3; return 0; }
    return 1;
}

static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }

static void bench(unsigned long reps)
{
    spu_context* master = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    spu_context* work = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    static const int ns[] = { 16, 64, 256 };
    for (int loop = 0; loop < 3; loop++)
        for (unsigned q = 0; q < 3; q++) {
            make_state(master, loop);
            memset(master->ls_store, 0, SPU_LS_SIZE);
            const uint32_t n = (uint32_t)ns[q];
            for (uint32_t k = 0; k < 2 * n + 8; k++) { put32(master->ls_store, 0x8000u + 4 * k, f2u(rfloat(0.5f))); put32(master->ls_store, 0x20000u + 4 * k, f2u(rfloat(0.5f))); }
            put32(master->ls_store, 0x30000u + 12, f2u(0.4f));
            if (loop == 0) { master->gpr[14]._u32[0] = 0x8000; master->gpr[15]._u32[0] = 0x20000; master->gpr[19]._u32[0] = 0x30000; master->gpr[16]._u32[0] = 0; master->gpr[17]._u32[0] = n; }
            else if (loop == 2) { master->gpr[18]._u32[0] = 0x8000; master->gpr[20]._u32[0] = 0x20000; master->gpr[19]._u32[0] = 0x30000; master->gpr[14]._u32[0] = 0; master->gpr[101]._u32[0] = n; }
            else { master->gpr[13]._u32[0] = 0x8000; master->gpr[15]._u32[0] = 0x20000; master->gpr[100]._u32[0] = 0; master->gpr[14]._u32[0] = 0x20000; master->gpr[16]._u32[0] = 0x8000 + 4 * n; }
            double best[2] = { 1e30, 1e30 };
            for (int mode = 0; mode < 2; mode++)
                for (unsigned long r = 0; r < reps; r++) {
                    memcpy(work, master, sizeof *work);
                    SET_NATIVE(mode); g_h_stop = 1; work->tramp_fn = 0;
                    spu_lifted_fn f = rd_dispatch(work, RD_LSA + k_entry[loop]);
                    const uint64_t t0 = now_ns();
                    f(work);
                    const double d = (double)(now_ns() - t0);
                    if (d < best[mode]) best[mode] = d;
                }
            printf("loop %d, %3u slots: lifted best %7.0f ns (%.1f ns/slot) | native best %6.0f ns (%.1f ns/slot) | %.1fx\n", loop + 1, n, best[0], best[0] / n, best[1], best[1] / n, best[0] / best[1]);
        }
}

static int negative_controls(spu_context* orig, spu_context* ref, spu_context* t, unsigned want)
{
    unsigned done = 0, bad = 0;
    for (unsigned guard = 0; done < want && guard < want * 60; guard++) {
        const int loop = (int)(done % 3);
        make_state(orig, loop);
        memcpy(ref, orig, sizeof *orig); memcpy(t, orig, sizeof *orig);
        if (!run(t, 1, loop)) continue;
        done++;
        run(ref, 0, loop);
        for (int v = 0; v < 3; v++) {
            memcpy(t, orig, sizeof *orig);
            SET_NATIVE(1); t->tramp_fn = 0; g_h_stop = 1;
            const unsigned ran0 = rd_native_ran(), miss0 = rd_native_misses(k_entry[loop]);
            spu_lifted_fn f = rd_dispatch(t, RD_LSA + k_entry[loop]);
            rd_break(t, v, 322);
            f(t);
            int reg = 0;
            const int same = same_result(t, ref, &reg, v != 0);
            if (rd_native_ran() != ran0 || rd_native_misses(k_entry[loop]) == miss0 || !same) {
                if (bad++ < 5) fprintf(stderr, "NEGATIVE CONTROL FAILED (loop %d, %s): native ran %u, misses +%u, result %s\n", loop + 1, rd_break_name[v],
                                       rd_native_ran() - ran0, rd_native_misses(k_entry[loop]) - miss0, same ? "same" : "differs from the lifted one");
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
    setenv("PS3_NATIVE_AUD_ALLPASS", mode == 1 ? "2" : "1", 1);      /* the mode is read from the environment by the native itself */
    rd_register_module(322, relocmod_0090ce80_spu_recomp_register);          /* relocmods_register.c */
    if (s_native_n != 6 || s_native[0].addr != AP_L1 || s_native[1].addr != AP_L2 || s_native[2].addr != AP_L3 || s_native[3].addr != AP_L1_EXIT || s_native[4].addr != AP_L2_EXIT ||
        s_native[5].addr != AP_L3_EXIT) {
        fprintf(stderr, "REGISTRATION: the native's constructor left %d table entries (want 6)\n", s_native_n);
        return 2;
    }
    rd_native_enable(1);
    if (mode == 2) { bench(cases); return 0; }
    spu_context* a = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    spu_context* b = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    unsigned long taken[3] = { 0, 0, 0 }, declined[3] = { 0, 0, 0 }, bad = 0, by_style[7] = { 0 };
    for (unsigned long c = 0; c < cases; c++) {
        const int loop = (int)(c % 3);
        make_state(a, loop);
        memcpy(b, a, sizeof *a);
        const unsigned long long cb = s_st[loop].bad;
        run(a, 0, loop);
        const int h = run(b, 1, loop);
        if (h || mode == 1) { taken[loop]++; by_style[g_case.style]++; } else declined[loop]++;
        int reg = 0;
        if (!same_result(a, b, &reg, 1) || s_st[loop].bad != cb) {
            if (bad++ < 6) {
                fprintf(stderr, "case %lu DIFFER: loop %d reg %d, hook %d, check-bad %llu  n %d style %d a %X b %X c %X\n", c, loop + 1, reg, h, s_st[loop].bad - cb, g_case.n, g_case.style, g_case.a, g_case.b, g_case.c);
                if (reg >= 0) fprintf(stderr, "   r%d lifted %08X %08X %08X %08X native %08X %08X %08X %08X\n", reg, a->gpr[reg]._u32[0], a->gpr[reg]._u32[1], a->gpr[reg]._u32[2], a->gpr[reg]._u32[3],
                                      b->gpr[reg]._u32[0], b->gpr[reg]._u32[1], b->gpr[reg]._u32[2], b->gpr[reg]._u32[3]);
                int shown = 0;
                for (uint32_t i = 0; reg == -2 && i < SPU_LS_SIZE && shown < 6; i++)
                    if (a->ls_store[i] != b->ls_store[i]) { fprintf(stderr, "   ls[%05X] lifted %02X native %02X\n", i, a->ls_store[i], b->ls_store[i]); shown++; }
            }
        }
    }
    printf("cases %lu: native took %lu (loop 1) + %lu (loop 2) + %lu (loop 3), declined %lu + %lu + %lu, DIFFER %lu\n", cases, taken[0], taken[1], taken[2], declined[0], declined[1], declined[2], bad);
    printf("taken by style:");
    for (int i = 0; i < 7; i++) printf(" %lu", by_style[i]);
    for (int l = 0; l < 3; l++)
        printf("\nloop %d stats: calls %llu native %llu passes %llu; declines: passes %llu address %llu fpcr %llu; stopped early %llu", l + 1, s_st[l].calls, s_st[l].native, s_st[l].passes,
               s_st[l].declined[DECL_PASSES], s_st[l].declined[DECL_ADDR], s_st[l].declined[DECL_FPCR], s_st[l].declined[DECL_STOP]);
    if (mode == 1) printf("; check: compared %llu + %llu + %llu, differ %llu + %llu + %llu, unverified %llu + %llu + %llu", s_st[0].cmp, s_st[1].cmp, s_st[2].cmp, s_st[0].bad, s_st[1].bad, s_st[2].bad, s_st[0].unver, s_st[1].unver, s_st[2].unver);
    printf("\nreal dispatch: native table entries %d, misses %u + %u + %u\n", s_native_n, rd_native_misses(AP_L1), rd_native_misses(AP_L2), rd_native_misses(AP_L3));
    if (mode == 0) {
        if (taken[0] == 0 || taken[1] == 0 || taken[2] == 0) { fprintf(stderr, "REAL_DISPATCH: a native never ran (taken %lu / %lu / %lu)\n", taken[0], taken[1], taken[2]); bad++; }
        const unsigned long long own = s_st[0].native + s_st[1].native + s_st[2].native;
        if (rd_native_ran() != own) { fprintf(stderr, "REAL_DISPATCH: g_spu_native_ran %u, the natives' own count %llu\n", rd_native_ran(), own); bad++; }
        printf("g_spu_native_ran %u == natives' own %llu\n", rd_native_ran(), own);
    } else if (!g_aud_allpass_check || s_st[0].cmp == 0 || s_st[1].cmp == 0 || s_st[2].cmp == 0) { fprintf(stderr, "check run: g_aud_allpass_check %d, compared %llu + %llu + %llu\n", g_aud_allpass_check, s_st[0].cmp, s_st[1].cmp, s_st[2].cmp); bad++; }
    if (mode == 0 && negative_controls(a, b, (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull), 300)) bad++;
    printf("%s\n", bad ? "RESULT: FAIL" : "RESULT: PASS");
    return bad ? 1 : 0;
}
