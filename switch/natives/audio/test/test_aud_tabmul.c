/* test_aud_tabmul.c -- replay test of switch/natives/audio/aud_tabmul_native.c (the table-gain loop of relocmod_008f7300 function 0x2320, label
 * loc_00002568) against the lifted loop, through the engine's own dispatch code (real_dispatch.h: lines of spu_channels.c, cut out verbatim; the native
 * registered by its own constructor; the module resident in a context slot as a GET leaves it; the standalone chunk 0x2568 found by spu_lifted_lookup, which
 * sets code_base; a stop at the chunk the loop falls into). The reference run is the same dispatch with the native table switched off.
 *
 * Compared after a run: the whole 256 KB store and ALL 128 registers, all four words (the hand-over leaves the lifted code's own last pass to produce every
 * temporary, and the native carries all four words of the accumulator and the index), pc and code_base. Nothing is excused.
 * Cases: 1..80 samples; sample words (integers: small, full 32-bit, negative), table words (audio-range floats, denormals, -0, Inf/NaN, exponent 255), the
 * accumulator / step / threshold registers with random words 1..3 (the lanes the store never sees), index steps of either sign and size, the table
 * anywhere (also overlapping the samples), misaligned sample or table words (declined at that pass), addresses past the end of the store.
 *   test_aud_tabmul <cases> <seed> [mode]   mode 0 = replay + negative controls; 1 = the native's check run (PS3_NATIVE_AUD=2); 2 = benchmark */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>

#include "aud_tabmul_native.c"
#include "real_dispatch.h"

void relocmod_008f7300_spu_recomp_register(void);
extern int g_h_stop;
#define RD_LSA 0x10000u
#define RD_SPAN 0x8080u
#define SET_NATIVE(m) rd_native_enable(m)

static uint64_t rs = 88172645463325252ull;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 16); }
static uint32_t rr(uint32_t lo, uint32_t hi) { return lo + rnd() % (hi - lo + 1); }
static int chance(int percent) { return (int)(rnd() % 100) < percent; }
static uint32_t f2u(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static float rfloat(float scale) { const float m = (float)(rnd() & 0xFFFFFF) / 16777216.0f; return (rnd() & 1 ? -m : m) * scale; }
static void put32(uint8_t* ls, uint32_t a, uint32_t v) { if ((uint64_t)a + 4 > SPU_LS_SIZE) return; v = __builtin_bswap32(v); memcpy(ls + a, &v, 4); }

static uint32_t sample_word(void)
{
    switch (rnd() % 6) {
    case 0: return rnd() % 64;
    case 1: return 0u - (rnd() % 64);
    case 2: return rnd();
    case 3: return rnd() & 0xFFFF;
    case 4: return 0x7FFFFFFFu - (rnd() & 3);
    default: return (uint32_t)(int32_t)((int)(rnd() % 65536) - 32768);
    }
}
static uint32_t table_word(int bad_profile)
{
    if (bad_profile && chance(30)) {
        switch (rnd() % 6) {
        case 0: return 0x7F800000u | (rnd() & 0x807FFFFFu);
        case 1: return 0x7FFFFFFFu;
        case 2: return 0xFFFFFFFFu;
        case 3: return 0x7F7FFFFFu;
        case 4: return rnd() & 0x007FFFFFu;
        default: return 0x80000000u;
        }
    }
    return f2u(rfloat(chance(10) ? 0.001f : 2.0f));
}

static struct { int style, n; uint32_t r8, r20; } g_case;

static void make_state(spu_context* ctx)
{
    memset(ctx, 0, sizeof *ctx);
    uint8_t* ls = ctx->ls_store;
    for (uint32_t i = 0; i < SPU_LS_SIZE; i += 4) put32(ls, i, chance(50) ? rnd() : 0x5A5A5A5Au);
    for (int i = 0; i < 128; i++) for (int k = 0; k < 4; k++) ctx->gpr[i]._u32[k] = chance(30) ? 0xFFFFFFFFu * (rnd() & 1) : rnd();
    const int style = (int)(rnd() % 7), bad_profile = chance(30);
    const int n = chance(8) ? 1 : (int)rr(2, 80);
    const uint32_t c0 = chance(70) ? 0 : rr(0, 5);
    uint32_t r8 = rr(0x4000, 0x20000) & ~3u, r20 = rr(0x24000, 0x2C000) & ~3u;
    if (style == 1) r20 = (r8 + 4u * rr(0, (uint32_t)n)) & ~3u;                    /* the table inside the samples */
    if (style == 5) { r8 = SPU_LS_SIZE - 4u * rr(2, 40); r20 = SPU_LS_SIZE - 4u * rr(8, 60); }
    if (chance(2)) r8 += rr(1, 3);
    if (chance(2)) r20 += rr(1, 3);
    /* a Bresenham step: the index moves by r18 when the accumulator stays under the threshold r15, by r13 otherwise (any signs and sizes) */
    const int32_t thr = (int32_t)rr(1, 5000), stp = (int32_t)rr(0, 5000);
    const int32_t i1 = style == 2 ? (int32_t)rr(0, 9) - 4 : (int32_t)rr(0, 3), i2 = style == 2 ? (int32_t)rr(0, 9) - 4 : (int32_t)rr(0, 3);
    for (int k = 0; k < n + 2; k++) put32(ls, (r8 + 4u * (uint32_t)k) & ~3u, sample_word());
    for (int k = 0; k < 4 * n + 16; k++) put32(ls, (r20 + 4u * (uint32_t)k) & ~3u, table_word(bad_profile));
    ctx->gpr[8]._u32[0] = r8; ctx->gpr[20]._u32[0] = r20;
    ctx->gpr[12]._u32[0] = (uint32_t)stp; ctx->gpr[15]._u32[0] = (uint32_t)thr;
    ctx->gpr[13]._u32[0] = (uint32_t)i1; ctx->gpr[18]._u32[0] = (uint32_t)i2;
    ctx->gpr[11]._u32[0] = (uint32_t)(int32_t)(rr(0, 2u * (uint32_t)thr) - (uint32_t)thr);
    ctx->gpr[16]._u32[0] = rr(0, 5);
    ctx->gpr[17]._u32[0] = c0; ctx->gpr[19]._u32[0] = c0 + (uint32_t)n;
    if (chance(5)) ctx->gpr[11]._u32[0] = rnd();                                    /* arbitrary accumulators too */
    ctx->code_base = RD_LSA;
    ctx->gpr[0]._u32[0] = RD_LSA + 0x5C0u;
    ctx->host_depth = 1;
    rd_kernel_ids(ctx, 100, 0);                                      /* the audio SPURS kernel's image id, no resident overlay */
    rd_make_resident(ctx, rd_pick_slot(rnd()), 314, RD_LSA, RD_SPAN, 0x8F7300u);   /* the module resident, as a GET leaves it */
    g_case.style = style; g_case.n = n; g_case.r8 = r8; g_case.r20 = r20;
}

static int run(spu_context* c, int native)
{
    SET_NATIVE(native); g_h_stop = 1; c->tramp_fn = 0;
    const unsigned ran = rd_native_ran();
    spu_lifted_fn f = rd_dispatch(c, RD_LSA + TM_LOOP);              /* spu_lifted_lookup: slot -> spu_lookup(pc - lsa, 314), code_base = lsa */
    if (!f) { fprintf(stderr, "REAL_DISPATCH: spu_lifted_lookup found no function for pc 0x%X\n", RD_LSA + TM_LOOP); abort(); }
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
    static const int ns[] = { 16, 64, 256, 1024 };
    for (unsigned q = 0; q < 4; q++) {
        make_state(master);
        memset(master->ls_store, 0, SPU_LS_SIZE);
        const uint32_t n = (uint32_t)ns[q];
        for (uint32_t k = 0; k < n + 2; k++) put32(master->ls_store, 0x8000u + 4 * k, 100u + k);
        for (uint32_t k = 0; k < n + 8; k++) put32(master->ls_store, 0x20000u + 4 * k, f2u(0.5f + 0.001f * (float)k));
        static const int zr[] = { 11, 13, 15, 16, 17, 18, 19, 12, 8, 20 };
        for (unsigned z = 0; z < sizeof zr / sizeof zr[0]; z++) for (int i = 0; i < 4; i++) master->gpr[zr[z]]._u32[i] = 0;
        master->gpr[8]._u32[0] = 0x8000; master->gpr[20]._u32[0] = 0x20000; master->gpr[12]._u32[0] = 3; master->gpr[15]._u32[0] = 8;
        master->gpr[13]._u32[0] = 0; master->gpr[18]._u32[0] = 1; master->gpr[19]._u32[0] = n;
        double best[2] = { 1e30, 1e30 };
        for (int mode = 0; mode < 2; mode++)
            for (unsigned long r = 0; r < reps; r++) {
                memcpy(work, master, sizeof *work);
                SET_NATIVE(mode); g_h_stop = 1; work->tramp_fn = 0;
                spu_lifted_fn f = rd_dispatch(work, RD_LSA + TM_LOOP);
                const uint64_t t0 = now_ns();
                f(work);
                const double d = (double)(now_ns() - t0);
                if (d < best[mode]) best[mode] = d;
            }
        printf("%4u samples: lifted best %7.0f ns (%.1f ns/sample) | native best %6.0f ns (%.1f ns/sample) | %.1fx\n", n, best[0], best[0] / n, best[1], best[1] / n, best[0] / best[1]);
    }
}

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
            SET_NATIVE(1); t->tramp_fn = 0; g_h_stop = 1;
            const unsigned ran0 = rd_native_ran(), miss0 = rd_native_misses(TM_LOOP);
            spu_lifted_fn f = rd_dispatch(t, RD_LSA + TM_LOOP);
            rd_break(t, v, 314);
            f(t);
            int reg = 0;
            const int same = same_result(t, ref, &reg, v != 0);
            if (rd_native_ran() != ran0 || rd_native_misses(TM_LOOP) == miss0 || !same) {
                if (bad++ < 5) fprintf(stderr, "NEGATIVE CONTROL FAILED (%s): native ran %u, misses +%u, result %s\n", rd_break_name[v],
                                       rd_native_ran() - ran0, rd_native_misses(TM_LOOP) - miss0, same ? "same" : "differs from the lifted one");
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
    setenv("PS3_NATIVE_AUD_TABMUL", mode == 1 ? "2" : "1", 1);      /* the mode is read from the environment by the native itself */
    rd_register_module(314, relocmod_008f7300_spu_recomp_register);          /* relocmods_register.c */
    if (s_native_n != 2 || s_native[0].addr != TM_LOOP || s_native[1].addr != TM_EXIT) {
        fprintf(stderr, "REGISTRATION: the native's constructor left %d table entries (want 2)\n", s_native_n);
        return 2;
    }
    rd_native_enable(1);
    if (mode == 2) { bench(cases); return 0; }
    spu_context* a = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    spu_context* b = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    unsigned long taken = 0, declined = 0, bad = 0, by_style[7] = { 0 };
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
                fprintf(stderr, "case %lu DIFFER: reg %d, hook %d, check-bad %llu  n %d style %d r8 %X r20 %X\n", c, reg, h, s_st.bad - cb, g_case.n, g_case.style, g_case.r8, g_case.r20);
                if (reg >= 0) fprintf(stderr, "   r%d lifted %08X %08X %08X %08X native %08X %08X %08X %08X\n", reg, a->gpr[reg]._u32[0], a->gpr[reg]._u32[1], a->gpr[reg]._u32[2], a->gpr[reg]._u32[3],
                                      b->gpr[reg]._u32[0], b->gpr[reg]._u32[1], b->gpr[reg]._u32[2], b->gpr[reg]._u32[3]);
                int shown = 0;
                for (uint32_t i = 0; reg == -2 && i < SPU_LS_SIZE && shown < 6; i++)
                    if (a->ls_store[i] != b->ls_store[i]) { fprintf(stderr, "   ls[%05X] lifted %02X native %02X\n", i, a->ls_store[i], b->ls_store[i]); shown++; }
            }
        }
    }
    printf("cases %lu: native took %lu, declined %lu, DIFFER %lu\n", cases, taken, declined, bad);
    printf("taken by style:");
    for (int i = 0; i < 7; i++) printf(" %lu", by_style[i]);
    printf("\nnative stats: calls %llu native %llu passes %llu; declines: passes %llu address %llu fpcr %llu; stopped early %llu", s_st.calls, s_st.native, s_st.passes,
           s_st.declined[DECL_PASSES], s_st.declined[DECL_ADDR], s_st.declined[DECL_FPCR], s_st.declined[DECL_STOP]);
    if (mode == 1) printf("; check: compared %llu differ %llu unverified %llu", s_st.cmp, s_st.bad, s_st.unver);
    printf("\nreal dispatch: native table entries %d, misses %u\n", s_native_n, rd_native_misses(TM_LOOP));
    if (mode == 0) {
        if (taken == 0) { fprintf(stderr, "REAL_DISPATCH: the native never ran (taken 0 of %lu cases)\n", cases); bad++; }
        if (rd_native_ran() != s_st.native) { fprintf(stderr, "REAL_DISPATCH: g_spu_native_ran %u, the native's own count %llu\n", rd_native_ran(), s_st.native); bad++; }
        printf("g_spu_native_ran %u == native's own %llu\n", rd_native_ran(), s_st.native);
    } else if (!g_aud_tabmul_check || s_st.cmp == 0) { fprintf(stderr, "check run: g_aud_tabmul_check %d, compared %llu\n", g_aud_tabmul_check, s_st.cmp); bad++; }
    if (mode == 0 && negative_controls(a, b, (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull), 300)) bad++;
    printf("%s\n", bad ? "RESULT: FAIL" : "RESULT: PASS");
    return bad ? 1 : 0;
}
