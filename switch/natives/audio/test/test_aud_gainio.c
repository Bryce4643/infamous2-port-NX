/* test_aud_gainio.c -- replay test of switch/natives/audio/aud_gainio_native.c (loops A and C of relocmod_00905b00's channel code) against the
 * lifted loops, through the engine's own dispatch code (real_dispatch.h: lines of spu_channels.c, cut out verbatim; the native registered by its own
 * constructor; the module resident in a context slot as a GET leaves it; the standalone chunks 0x12B0 / 0x14F8 found by spu_lifted_lookup, which
 * sets code_base; stops at the chunks the loops fall into). The reference run is the same dispatch with the native table switched off.
 *
 * Compared after a run: the whole 256 KB store and ALL 128 registers, all four words (the hand-over leaves the lifted code's own last pass to produce
 * every temporary, and the native keeps all four words of loop A's running maximum); pc and code_base. Nothing is excused: the state after the
 * loop is the lifted state, bit for bit.
 * Cases: 1..40 slots; the stack buffer, the pointer table, the slot buffer and the targets placed apart, overlapping each other (slot buffer = stack
 * buffer, table inside the stack buffer, targets inside the slot buffer ...), r1 aligned to 16 and not, misaligned words (declined at that pass), addresses
 * past the end of the store, data from audio range through denormals, -0, Inf/NaN and exponent-255 words, gains likewise.
 *   test_aud_gainio <cases> <seed> [mode]   mode 0 = replay + negative controls; 1 = the native's check run (PS3_NATIVE_AUD=2); 2 = benchmark */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>

#include "aud_gainio_native.c"
#include "real_dispatch.h"

void relocmod_00905b00_spu_recomp_register(void);
int g_aud_gain_check;   /* the merged body of function 0x30 carries the gain native's exit guard too (lift_post.py patches all hooks); this test never runs it */
extern int g_h_stop;
#define RD_LSA 0x10000u
#define RD_SPAN 0x1E80u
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

static struct { int loop, style, n; uint32_t r1, r10, r17, r18, r13; } g_case;

/* loop: 0 = A (0x12B0), 1 = C (0x14F8) */
static void make_state(spu_context* ctx, int loop)
{
    memset(ctx, 0, sizeof *ctx);
    uint8_t* ls = ctx->ls_store;
    for (uint32_t i = 0; i < SPU_LS_SIZE; i += 4) put32(ls, i, chance(50) ? rnd() : 0x5A5A5A5Au);
    for (int i = 0; i < 128; i++) for (int k = 0; k < 4; k++) ctx->gpr[i]._u32[k] = chance(30) ? data_word(P_SPECIAL) : rnd();
    const Profile pr = chance(60) ? P_AUDIO : chance(60) ? P_SPECIAL : P_BIG;
    const int style = (int)(rnd() % 7);   /* 0..2 apart, 3 slot buffer = stack buffer, 4 table inside the stack buffer, 5 targets inside the slot buffer, 6 near the end of the store */
    const int n = chance(8) ? 1 : (int)rr(2, 40);
    const uint32_t c0 = chance(70) ? 0 : rr(0, 5), off = 4 * c0;
    uint32_t r1 = (rr(0x3A000, 0x3E000) & ~15u) + (chance(15) ? 4u * rr(1, 3) : 0);
    uint32_t r13 = chance(90) ? r1 + 64 : (rr(0x30000, 0x38000) & ~3u);
    uint32_t r17 = rr(0x4000, 0x20000) & ~3u;
    uint32_t r18 = rr(0, 0x100) & ~3u;
    if (style == 3) r17 = r1 + 32u;
    if (style == 4) r13 = r1 + 32u + 4u * rr(0, 4);
    if (style == 6) { r17 = SPU_LS_SIZE - 4u * rr(2, 12); r1 = SPU_LS_SIZE - 16u * rr(8, 30); r13 = r1 + 64; }
    if (chance(2)) r17 += rr(1, 3);                                  /* misaligned slot buffer: declined at the first pass */
    if (chance(2)) r13 += rr(1, 3);
    if (chance(1)) r18 += rr(1, 3);
    for (int k = 0; k < n + 2; k++) {                                /* stack buffer words, slot words, table entries, targets */
        put32(ls, (r1 + 32u + off + 4u * (uint32_t)k) & ~3u, data_word(pr));
        put32(ls, (r17 + off + 4u * (uint32_t)k) & ~3u, data_word(pr));
        uint32_t tgt = (rr(0x28000, 0x2C000) & ~3u);
        if (style == 5) tgt = (r17 + off + 4u * rr(0, (uint32_t)n)) & ~3u;
        if (style == 2 && chance(30)) tgt = (r1 + 32u + off + 4u * rr(0, (uint32_t)n)) & ~3u;
        if (chance(2)) tgt = SPU_LS_SIZE - rr(0, 3);
        if (chance(1)) tgt += 1;
        put32(ls, r13 + off + 4u * (uint32_t)k, tgt - r18);          /* the table entry p: p + r18 is the target */
        put32(ls, tgt & ~3u, data_word(pr));
    }
    ctx->gpr[1]._u32[0] = r1; ctx->gpr[13]._u32[0] = r13; ctx->gpr[17]._u32[0] = r17; ctx->gpr[18]._u32[0] = r18;
    ctx->gpr[21]._u32[0] = c0 + (uint32_t)n;
    ctx->gpr[24]._u32[0] = chance(95) ? 0x80000000u : rnd();
    if (loop == 0) {
        ctx->gpr[10]._u32[0] = off; ctx->gpr[11]._u32[0] = c0;
        ctx->gpr[20]._u32[0] = chance(20) ? 0 : f2u(fabsf(rfloat(chance(80) ? 1.0f : 8.0f)));
        if (chance(3)) ctx->gpr[20]._u32[0] = data_word(P_SPECIAL);
    } else {
        ctx->gpr[7]._u32[0] = off; ctx->gpr[8]._u32[0] = c0;
        ctx->gpr[9]._u32[0] = chance(85) ? f2u(rfloat(2.0f)) : data_word(P_SPECIAL);
    }
    ctx->code_base = RD_LSA;
    ctx->gpr[0]._u32[0] = RD_LSA + 0x5C0u;
    ctx->host_depth = 1;
    rd_kernel_ids(ctx, 100, 0);                                      /* the audio SPURS kernel's image id, no resident overlay */
    rd_make_resident(ctx, rd_pick_slot(rnd()), 318, RD_LSA, RD_SPAN, 0x905B00u);   /* the module resident, as a GET leaves it */
    g_case.loop = loop; g_case.style = style; g_case.n = n; g_case.r1 = r1; g_case.r10 = off; g_case.r17 = r17; g_case.r18 = r18; g_case.r13 = r13;
}

static const uint32_t k_entry[2] = { GIO_A, GIO_C };

static int run(spu_context* c, int native, int loop)
{
    SET_NATIVE(native); g_h_stop = 1; c->tramp_fn = 0;
    const unsigned ran = rd_native_ran();
    spu_lifted_fn f = rd_dispatch(c, RD_LSA + k_entry[loop]);        /* spu_lifted_lookup: slot -> spu_lookup(pc - lsa, 318), code_base = lsa */
    if (!f) { fprintf(stderr, "REAL_DISPATCH: spu_lifted_lookup found no function for pc 0x%X\n", RD_LSA + k_entry[loop]); abort(); }
    if (c->code_base != RD_LSA) { fprintf(stderr, "REAL_DISPATCH: code_base 0x%X after dispatch\n", c->code_base); abort(); }
    f(c);
    return (int)(rd_native_ran() - ran);
}

/* 1 when a and b agree on everything the native promises */
static int same_result(const spu_context* a, const spu_context* b, int loop, int* reg, int with_pc)
{
    for (int r = 0; r < 128; r++) {
        if (memcmp(&a->gpr[r], &b->gpr[r], 16)) { *reg = r; return 0; }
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
    static const int ns[] = { 8, 32, 128 };
    for (int loop = 0; loop < 2; loop++)
        for (unsigned q = 0; q < 3; q++) {
            make_state(master, loop);
            memset(master->ls_store, 0, SPU_LS_SIZE);
            const uint32_t n = (uint32_t)ns[q], r1 = 0x3C000, r13 = r1 + 64, r17 = 0x8000, r18 = 0x20;
            master->gpr[1]._u32[0] = r1; master->gpr[13]._u32[0] = r13; master->gpr[17]._u32[0] = r17; master->gpr[18]._u32[0] = r18;
            master->gpr[21]._u32[0] = n; master->gpr[24]._u32[0] = 0x80000000u;
            if (loop == 0) { master->gpr[10]._u32[0] = 0; master->gpr[11]._u32[0] = 0; master->gpr[20]._u32[0] = 0; }
            else { master->gpr[7]._u32[0] = 0; master->gpr[8]._u32[0] = 0; master->gpr[9]._u32[0] = f2u(0.9f); }
            for (uint32_t k = 0; k < n + 2; k++) {
                put32(master->ls_store, r1 + 32 + 4 * k, f2u(rfloat(0.5f)));
                put32(master->ls_store, r17 + 4 * k, f2u(rfloat(0.5f)));
                put32(master->ls_store, r13 + 4 * k, 0x20000u + 0x40u * k - r18);
                put32(master->ls_store, 0x20000u + 0x40u * k, f2u(rfloat(0.5f)));
            }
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
            printf("loop %c, %3u slots: lifted best %7.0f ns (%.1f ns/slot) | native best %6.0f ns (%.1f ns/slot) | %.1fx\n", loop ? 'C' : 'A', n, best[0], best[0] / n, best[1], best[1] / n, best[0] / best[1]);
        }
}

static int negative_controls(spu_context* orig, spu_context* ref, spu_context* t, unsigned want)
{
    unsigned done = 0, bad = 0;
    for (unsigned guard = 0; done < want && guard < want * 60; guard++) {
        const int loop = (int)(done & 1);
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
            rd_break(t, v, 318);
            f(t);
            int reg = 0;
            const int same = same_result(t, ref, loop, &reg, v != 0);
            if (rd_native_ran() != ran0 || rd_native_misses(k_entry[loop]) == miss0 || !same) {
                if (bad++ < 5) fprintf(stderr, "NEGATIVE CONTROL FAILED (loop %c, %s): native ran %u, misses +%u, result %s\n", loop ? 'C' : 'A', rd_break_name[v],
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
    setenv("PS3_NATIVE_AUD_GAINIO", mode == 1 ? "2" : "1", 1);      /* the mode is read from the environment by the native itself */
    rd_register_module(318, relocmod_00905b00_spu_recomp_register);          /* relocmods_register.c */
    if (s_native_n != 4 || s_native[0].addr != GIO_A || s_native[1].addr != GIO_C || s_native[2].addr != GIO_A_EXIT || s_native[3].addr != GIO_C_EXIT) {
        fprintf(stderr, "REGISTRATION: the native's constructor left %d table entries (want 4)\n", s_native_n);
        return 2;
    }
    rd_native_enable(1);
    if (mode == 2) { bench(cases); return 0; }
    spu_context* a = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    spu_context* b = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    unsigned long taken[2] = { 0, 0 }, declined[2] = { 0, 0 }, bad = 0, by_style[7] = { 0 }, passes_total = 0;
    for (unsigned long c = 0; c < cases; c++) {
        const int loop = (int)(c & 1);
        make_state(a, loop);
        memcpy(b, a, sizeof *a);
        const unsigned long long cb = s_st[loop].bad, pb = s_st[loop].passes;
        run(a, 0, loop);
        const int h = run(b, 1, loop);
        if (h || mode == 1) { taken[loop]++; by_style[g_case.style]++; passes_total += (unsigned long)(s_st[loop].passes - pb); } else declined[loop]++;
        int reg = 0;
        if (!same_result(a, b, loop, &reg, 1) || s_st[loop].bad != cb) {
            if (bad++ < 6) {
                fprintf(stderr, "case %lu DIFFER: loop %c reg %d, hook %d, check-bad %llu  n %d style %d r1 %X off %X r17 %X r18 %X r13 %X\n", c, loop ? 'C' : 'A', reg, h,
                        s_st[loop].bad - cb, g_case.n, g_case.style, g_case.r1, g_case.r10, g_case.r17, g_case.r18, g_case.r13);
                if (reg >= 0) fprintf(stderr, "   r%d lifted %08X %08X %08X %08X native %08X %08X %08X %08X\n", reg, a->gpr[reg]._u32[0], a->gpr[reg]._u32[1], a->gpr[reg]._u32[2], a->gpr[reg]._u32[3],
                                      b->gpr[reg]._u32[0], b->gpr[reg]._u32[1], b->gpr[reg]._u32[2], b->gpr[reg]._u32[3]);
                int shown = 0;
                for (uint32_t i = 0; reg == -2 && i < SPU_LS_SIZE && shown < 6; i++)
                    if (a->ls_store[i] != b->ls_store[i]) { fprintf(stderr, "   ls[%05X] lifted %02X native %02X\n", i, a->ls_store[i], b->ls_store[i]); shown++; }
            }
        }
    }
    printf("cases %lu: native took %lu (loop A) + %lu (loop C), declined %lu + %lu, DIFFER %lu\n", cases, taken[0], taken[1], declined[0], declined[1], bad);
    printf("taken by style:");
    for (int i = 0; i < 7; i++) printf(" %lu", by_style[i]);
    for (int l = 0; l < 2; l++)
        printf("\nloop %c stats: calls %llu native %llu passes %llu; declines: passes %llu address %llu fpcr %llu; stopped early %llu%s", l ? 'C' : 'A', s_st[l].calls, s_st[l].native, s_st[l].passes,
               s_st[l].declined[DECL_PASSES], s_st[l].declined[DECL_ADDR], s_st[l].declined[DECL_FPCR], s_st[l].declined[DECL_STOP], mode == 1 ? "" : "");
    if (mode == 1) printf("; check: compared %llu + %llu, differ %llu + %llu, unverified %llu + %llu", s_st[0].cmp, s_st[1].cmp, s_st[0].bad, s_st[1].bad, s_st[0].unver, s_st[1].unver);
    printf("\nreal dispatch: native table entries %d, misses %u + %u\n", s_native_n, rd_native_misses(GIO_A), rd_native_misses(GIO_C));
    if (mode == 0) {
        if (taken[0] == 0 || taken[1] == 0) { fprintf(stderr, "REAL_DISPATCH: a native never ran (taken %lu / %lu)\n", taken[0], taken[1]); bad++; }
        const unsigned long long own = s_st[0].native + s_st[1].native;
        if (rd_native_ran() != own) { fprintf(stderr, "REAL_DISPATCH: g_spu_native_ran %u, the natives' own count %llu\n", rd_native_ran(), own); bad++; }
        printf("g_spu_native_ran %u == natives' own %llu\n", rd_native_ran(), own);
    } else if (!g_aud_gainio_check || s_st[0].cmp == 0 || s_st[1].cmp == 0) { fprintf(stderr, "check run: g_aud_gainio_check %d, compared %llu + %llu\n", g_aud_gainio_check, s_st[0].cmp, s_st[1].cmp); bad++; }
    if (mode == 0 && negative_controls(a, b, (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull), 300)) bad++;
    printf("%s\n", bad ? "RESULT: FAIL" : "RESULT: PASS");
    return bad ? 1 : 0;
}
