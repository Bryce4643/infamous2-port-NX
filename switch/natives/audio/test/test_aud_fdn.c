/* test_aud_fdn.c -- replay test of switch/natives/audio/aud_fdn_native.c against the lifted loop.
 *
 * The lifted module (work/port-switch/spu/relocmod_0090ce80/spu_recomp.c, compiled for x86-64 AVX2 with the Switch
 * build's -DSPU_LS_FASTPATH=1 -DSPU_FLOAT_RZ_ONLY=1, run under MXCSR 0xE040: the engine's x86 twin of FPCR
 * round-toward-zero + flush-to-zero) is the reference. Its standalone chunk func_00002AF8 is the loop with its two
 * hooks (patch_lifted.py twin), and func_00002DB0 stops the run where the loop ends. Each case builds a random local
 * store and register file, runs the chunk twice from the same state -- once with the hooks answering "declined", once
 * with the native -- and compares all 128 registers, the whole 256 KB local store, pc, and what the hook did.
 *
 * Cases: random stream geometry (byte offsets of every alignment, streams touching byte to byte, shared quadwords,
 * overlaps that must be declined), counters in quadwords the streams share, 1..40 passes, data from ordinary audio
 * ranges to denormals, -0, huge values, Inf and NaN patterns, coefficient vectors of every size, stale r38 and r36.
 *
 *   test_aud_fdn <cases> <seed> [mode]      mode 0 (default) replay; 1 = the check run (PS3_NATIVE_AUD=2 logic: the
 *                                           hooks compare themselves); AUD_MUTATE=<n> in the environment makes the
 *                                           native wrong in one way (negative control: the test must fail).
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "aud_fdn_native.c"

int g_aud_allpass_check;   /* the merged body of 0x16D8 carries the all-pass natives' exit guards too (lift_post.py patches every hook); this test never runs it */
void relocmod_0090ce80_spu_func_00002AF8(spu_context* ctx);   /* the lifted chunk: the loop (stubs.c: the runtime) */
extern int g_h_stop;
static int g_h_hooked;                                   /* the entry hook answered nonzero */
/* REAL_DISPATCH: no stub. spu_native_entry, the registry and spu_lifted_lookup are the engine's own lines (real_dispatch.h),
 * the module is registered like relocmods_register.c does and made resident like a GET does, and the lifted chunk is
 * found and entered the way the runtime finds and enters it (rd_dispatch). */
#include "real_dispatch.h"
void relocmod_0090ce80_spu_recomp_register(void);
#define RD_LSA 0x10000u
#define RD_SPAN 0x4C00u
#define SET_NATIVE(m) rd_native_enable((m) != 0)

/* ---------------------------------------------------------------------------------------------- random state */
static uint64_t rs = 88172645463325252ull;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 16); }
static uint32_t rr(uint32_t lo, uint32_t hi) { return lo + rnd() % (hi - lo + 1); }       /* inclusive */
static int chance(int percent) { return (int)(rnd() % 100) < percent; }

static uint32_t f2u(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static float rfloat(float scale)                     /* a signed value of a random magnitude below scale */
{
    const float m = (float)(rnd() & 0xFFFFFF) / 16777216.0f;
    return (rnd() & 1 ? -m : m) * scale;
}

typedef enum { P_AUDIO, P_SPECIAL, P_HUGE, P_NPROF } Profile;
static uint32_t data_word(Profile pr)
{
    if (pr == P_AUDIO) return f2u(rfloat(chance(10) ? 0.0001f : 0.7f));
    if (pr == P_HUGE) {                                          /* in range but large: up to the native's own limit */
        switch (rnd() % 6) {
        case 0: return f2u(rfloat(1e9f));                        /* below 2^30 = 1.07e9 */
        case 1: return AUD_LIM_IN - 1 - (rnd() % 3);
        case 2: return 0x80000000u | (AUD_LIM_IN - 1 - (rnd() % 3));
        case 3: return f2u(rfloat(1e5f));
        case 4: return AUD_LIM_IN + (rnd() % 3);                 /* just past it: that pass is the lifted code's */
        default: return f2u(rfloat(0.5f));
        }
    }
    /* P_SPECIAL: mostly values inside the native's range that stress the float rules, a few outside it */
    if (chance(2)) {
        switch (rnd() % 6) {
        case 0: return 0x7F7FFFFFu;
        case 1: return 0x7F800000u | (rnd() & 0x807FFFFFu);      /* Inf / NaN, either sign */
        case 2: return 0xFF800000u | (rnd() & 0x7FFFFF);
        case 3: return 0x7FFFFFFFu;
        case 4: return f2u(1e12f);
        default: return rnd();                                   /* any bits */
        }
    }
    switch (rnd() % 16) {
    case 0: return 0;
    case 1: return 0x80000000u;                                  /* -0 */
    case 2: return rr(1, 0x7FFFFF);                              /* denormal */
    case 3: return 0x80000000u | rr(1, 0x7FFFFF);
    case 4: return f2u(1e-30f * (float)(1 + (rnd() & 7)));
    case 5: return 0x00800000u | (rnd() & 0x7FFFFF);             /* smallest normals */
    case 6: return 0x80800000u | (rnd() & 0x7FFFFF);
    case 7: return f2u(1.0f);
    case 8: return f2u(-1.0f);
    case 9: return f2u(rfloat(1e-3f));
    case 10: return f2u(rfloat(4.0f));
    case 11: return f2u(rfloat(1e-37f));                         /* denormal products of normal factors */
    case 12: return f2u(rfloat(1e-20f));
    case 13: return f2u(rfloat(1e6f));
    case 14: return 0x3F800000u + (rnd() & 3);                   /* 1.0 + ulps: exact sums and cancellation */
    default: return f2u(rfloat(0.5f));
    }
}
static uint32_t coef_word(int kind)
{
    switch (kind) {
    case 0: return f2u(rfloat(1.0f));
    case 1: return f2u(0.5f + rfloat(0.45f));
    case 2: return rnd() % 4 ? f2u(rfloat(1.0f)) : (rnd() & 1 ? 0 : 0x80000000u);
    case 3: return f2u(rfloat(60.0f));                           /* inside the range of the native */
    case 4: return f2u(rfloat(70.0f));                           /* past it */
    case 5: return chance(50) ? AUD_LIM_C : AUD_LIM_C + 1;       /* its edge */
    case 6: return rr(1, 0x7FFFFF);
    default: return rnd();
    }
}

static void put32(uint8_t* ls, uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(ls + a, &v, 4); }

static struct { uint32_t n, sp[6], cs[4]; int pr, style, ck; } g_case;

static int fits(const uint32_t* lo, const uint32_t* len, int n, uint32_t a, uint32_t l)
{
    for (int i = 0; i < n; i++) if (a < lo[i] + len[i] && lo[i] < a + l) return 0;
    return 1;
}

/* a random state: returns the number of passes */
static uint32_t make_state(spu_context* ctx)
{
    uint8_t* ls = ctx->ls_store;
    for (uint32_t i = 0; i < SPU_LS_SIZE; i += 4) put32(ls, i, chance(50) ? rnd() : 0xA5A5A5A5u);
    for (int i = 0; i < 128; i++) for (int k = 0; k < 4; k++) ctx->gpr[i]._u32[k] = rnd();
    const uint32_t n = chance(60) ? rr(2, 12) : chance(60) ? rr(1, 40) : rr(1, 3);
    const Profile pr = chance(40) ? P_AUDIO : chance(60) ? P_SPECIAL : P_HUGE;
    uint32_t lo[10], len[10];
    int placed = 0;
    const int style = chance(75) ? (int)(rnd() % 4) : 4 + (int)(rnd() % 2);   /* 0..3 well apart, 4 touching, 5 overlapping allowed */
    uint32_t sp[6], cs[4];
    g_case.pr = (int)pr; g_case.style = style;
    uint32_t cursor = rr(0x400, 0x1000);
    for (int i = 0; i < 6; i++) {
        uint32_t a;
        for (int tries = 0;; tries++) {
            if (style == 4) { a = cursor + (chance(70) ? 0 : rr(0, 20)); a += chance(50) ? 0 : rr(0, 15) & ~0u; }
            else a = rr(0x200, SPU_LS_SIZE - 16 * n - 0x200 - 16);
            if (style < 4 && chance(60)) a &= ~15u;
            if (style == 5 && chance(30) && placed) a = lo[rnd() % placed] + rr(0, 40);
            if (style == 5 || fits(lo, len, placed, a, 16 * n)) break;
            if (tries > 200) { a = cursor; break; }
        }
        sp[i] = a; lo[placed] = a; len[placed] = 16 * n; placed++;
        cursor = a + 16 * n;
        if (cursor > SPU_LS_SIZE - 16 * 12 - 0x400) cursor = 0x400;
    }
    for (int i = 0; i < 4; i++) {
        uint32_t a;
        for (int tries = 0;; tries++) {
            a = (rr(0x200, SPU_LS_SIZE - 0x200) & ~3u);
            if (style == 4 && chance(50)) a = ((lo[rnd() % 6] + len[0]) + rr(0, 12)) & ~3u;     /* in a stream's last quad */
            if (style == 5 || fits(lo, len, placed, a, 4)) break;
            if (tries > 200) break;
        }
        cs[i] = a - 8; lo[placed] = a; len[placed] = 4; placed++;
        if (chance(1)) cs[i] += 2;                      /* a counter word off its alignment: declined */
    }
    if (chance(2)) sp[rnd() % 6] = SPU_LS_SIZE - rr(0, 40);   /* reaches the end of the store */
    for (int i = 0; i < 6; i++) for (uint32_t j = 0; j < 4 * n && sp[i] + 4 * j + 4 <= SPU_LS_SIZE; j++) put32(ls, sp[i] + 4 * j, data_word(pr));
    const uint32_t regno[6] = { 35, 34, 33, 32, 37, 39 };
    for (int i = 0; i < 6; i++) ctx->gpr[regno[i]]._u32[0] = sp[i];
    const uint32_t cno[4] = { 80, 83, 82, 81 };
    for (int i = 0; i < 4; i++) ctx->gpr[cno[i]]._u32[0] = cs[i];
    for (int i = 0; i < 4; i++) for (uint32_t j = 0; j < 4; j++)
        if (chance(2)) ctx->gpr[regno[i % 6]]._u32[j] = rnd();      /* odd upper lanes: they are carried too */
    /* loop control: r45 passes, r44 done so far (the lifted loop ends when r44 + 1 == r45) */
    const uint32_t done = chance(70) ? 0 : rr(0, 5);
    ctx->gpr[45]._u32[0] = n + done; ctx->gpr[44]._u32[0] = done;
    static const uint32_t k89[4] = { 0x00010203u, 0x04050607u, 0x10111213u, 0x14151617u };
    static const uint32_t k90[4] = { 0x08090A0Bu, 0x0C0D0E0Fu, 0x18191A1Bu, 0x1C1D1E1Fu };
    static const uint32_t k91[4] = { 0x00010203u, 0x08090A0Bu, 0x10111213u, 0x18191A1Bu };
    static const uint32_t k92[4] = { 0x04050607u, 0x0C0D0E0Fu, 0x14151617u, 0x1C1D1E1Fu };
    for (int i = 0; i < 4; i++) {
        ctx->gpr[89]._u32[i] = k89[i]; ctx->gpr[90]._u32[i] = k90[i];
        ctx->gpr[91]._u32[i] = k91[i]; ctx->gpr[92]._u32[i] = k92[i]; ctx->gpr[85]._u32[i] = 0xFFFFFFFFu;
    }
    if (chance(1)) ctx->gpr[89]._u32[rnd() & 3] ^= 4;           /* patterns that are not the module's: declined */
    if (chance(1)) ctx->gpr[85]._u32[rnd() & 3] = 0xFFFFFF00u;
    const int ck = chance(80) ? 1 : (int)(rnd() % 9);
    g_case.ck = ck; g_case.n = n; memcpy(g_case.sp, sp, sizeof sp); memcpy(g_case.cs, cs, sizeof cs);
    for (int i = 0; i < 4; i++) {
        ctx->gpr[87]._u32[i] = coef_word(ck == 1 ? 1 : ck); ctx->gpr[88]._u32[i] = coef_word(ck == 1 ? 0 : ck);
        ctx->gpr[98]._u32[i] = chance(80) ? 0xBF000000u : coef_word(rnd() % 6);
    }
    for (int i = 0; i < 4; i++) ctx->gpr[86]._u32[i] = data_word(chance(85) ? P_AUDIO : pr);
    /* r38: the first counter's word, as the loop head would hold it (the lifted loop reloads it from the store) */
    ctx->gpr[36] = spu_il(8);
    ctx->gpr[40] = spu_ls_read128(ctx, ctx->gpr[80]._u32[0] + 8u);
    ctx->gpr[42] = spu_ai(ctx->gpr[80], 8);
    ctx->gpr[38] = chance(90) ? spu_rotqby(ctx->gpr[40], ctx->gpr[42]) : ctx->gpr[38];
    if (chance(30)) ctx->gpr[36] = spu_ai(ctx->gpr[80], 44);    /* as after the prologue; the body writes it */
    ctx->code_base = 0x10000u;
    ctx->int_enable = 0; ctx->irq_saved = 0; ctx->host_depth = 0; ctx->tramp_fn = 0;
    rd_kernel_ids(ctx, 100, 0);                                         /* the audio SPURS kernel's image id, no resident overlay */
    rd_make_resident(ctx, rd_pick_slot(rnd()), 322, RD_LSA, RD_SPAN, 0x90CE80u);   /* the module resident, as a GET leaves it */
    return n;
}


/* ------------------------------------------------------------------------------------------------- benchmark mode */
#include <time.h>
static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }

/* a typical chunk: n passes, six 16-byte-aligned streams well apart (the lifted loop's code is the same for any
 * alignment; the native's loads and stores are unaligned-capable), audio-sized data, g = 0.9ish, d = 0.1ish, w = -0.5 */
static void make_typical(spu_context* ctx, uint32_t n, int align)
{
    memset(ctx, 0, sizeof *ctx);
    uint8_t* ls = ctx->ls_store;
    for (uint32_t i = 0; i < SPU_LS_SIZE; i += 4) put32(ls, i, f2u(rfloat(0.5f)));
    for (int i = 0; i < 128; i++) for (int k = 0; k < 4; k++) ctx->gpr[i]._u32[k] = rnd();
    uint32_t sp[6], cs[4];
    for (int i = 0; i < 6; i++) sp[i] = 0x2000u + 0x3000u * (uint32_t)i + (align ? 4u : 0u);
    for (int i = 0; i < 4; i++) cs[i] = 0x20000u + 0x40u * (uint32_t)i;
    const uint32_t regno[6] = { 35, 34, 33, 32, 37, 39 }, cno[4] = { 80, 83, 82, 81 };
    for (int i = 0; i < 6; i++) ctx->gpr[regno[i]]._u32[0] = sp[i];
    for (int i = 0; i < 4; i++) { ctx->gpr[cno[i]]._u32[0] = cs[i]; put32(ls, cs[i] + 8, 100u * (uint32_t)i); }
    ctx->gpr[45]._u32[0] = n; ctx->gpr[44]._u32[0] = 0;
    static const uint32_t k89[4] = { 0x00010203u, 0x04050607u, 0x10111213u, 0x14151617u };
    static const uint32_t k90[4] = { 0x08090A0Bu, 0x0C0D0E0Fu, 0x18191A1Bu, 0x1C1D1E1Fu };
    static const uint32_t k91[4] = { 0x00010203u, 0x08090A0Bu, 0x10111213u, 0x18191A1Bu };
    static const uint32_t k92[4] = { 0x04050607u, 0x0C0D0E0Fu, 0x14151617u, 0x1C1D1E1Fu };
    for (int i = 0; i < 4; i++) {
        ctx->gpr[89]._u32[i] = k89[i]; ctx->gpr[90]._u32[i] = k90[i]; ctx->gpr[91]._u32[i] = k91[i]; ctx->gpr[92]._u32[i] = k92[i];
        ctx->gpr[85]._u32[i] = 0xFFFFFFFFu; ctx->gpr[87]._u32[i] = f2u(0.9f + rfloat(0.05f)); ctx->gpr[88]._u32[i] = f2u(0.1f + rfloat(0.05f));
        ctx->gpr[98]._u32[i] = 0xBF000000u; ctx->gpr[86]._u32[i] = f2u(rfloat(0.1f));
    }
    ctx->gpr[36] = spu_il(8);
    ctx->gpr[40] = spu_ls_read128(ctx, ctx->gpr[80]._u32[0] + 8u);
    ctx->gpr[42] = spu_ai(ctx->gpr[80], 8);
    ctx->gpr[38] = spu_rotqby(ctx->gpr[40], ctx->gpr[42]);
    ctx->code_base = 0x10000u;
    rd_kernel_ids(ctx, 100, 0); rd_make_resident(ctx, 0, 322, RD_LSA, RD_SPAN, 0x90CE80u);
}

static void bench(unsigned long reps)
{
    static const uint32_t ns[] = { 4, 16, 32, 64 };
    spu_context* master = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    spu_context* work = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    for (unsigned a = 0; a < 2; a++)
    for (unsigned q = 0; q < sizeof ns / sizeof ns[0]; q++) {
        make_typical(master, ns[q], (int)a);
        double best[2] = { 1e30, 1e30 }, sum[2] = { 0, 0 };
        for (int mode = 0; mode < 2; mode++) {
            for (unsigned long r = 0; r < reps; r++) {
                memcpy(work, master, sizeof *work);
                SET_NATIVE(mode); g_h_hooked = 0; g_h_stop = 1; work->tramp_fn = 0;
                const uint64_t t0 = now_ns();
                relocmod_0090ce80_spu_func_00002AF8(work);
                const uint64_t t1 = now_ns();
                const double d = (double)(t1 - t0);
                if (d < best[mode]) best[mode] = d;
                sum[mode] += d;
            }
        }
        printf("n %2u passes (%3u samples), streams %s: lifted best %8.0f ns mean %8.0f | native best %7.0f ns mean %7.0f | per pass lifted %6.1f native %5.1f ns | speed-up best %.1fx mean %.1fx\n",
               ns[q], ns[q] * 4, a ? "4-byte offset" : "aligned", best[0], sum[0] / (double)reps, best[1], sum[1] / (double)reps,
               best[0] / ns[q], best[1] / ns[q], best[0] / best[1], sum[0] / sum[1]);
    }
}

static int run(spu_context* ctx, int native)
{
    SET_NATIVE(native); g_h_hooked = 0; g_h_stop = 1;
    ctx->tramp_fn = 0;
    const unsigned ran = rd_native_ran();
    spu_lifted_fn f = rd_dispatch(ctx, RD_LSA + AUD_LOOP);        /* spu_lifted_lookup: slot -> spu_lookup(pc - lsa, 322), code_base = lsa */
    if (!f) { fprintf(stderr, "REAL_DISPATCH: spu_lifted_lookup found no function for pc 0x%X\n", RD_LSA + AUD_LOOP); abort(); }
    if (ctx->code_base != RD_LSA) { fprintf(stderr, "REAL_DISPATCH: code_base 0x%X after dispatch\n", ctx->code_base); abort(); }
    f(ctx);
    return (int)(rd_native_ran() - ran);
}


/* Negative controls through the real matcher: the same call with the image match broken (rd_break) must NOT run the native
 * (the engine's counter stays, its miss counter goes up) and must leave what the lifted loop leaves. */
static int negative_controls(spu_context* orig, spu_context* ref, spu_context* t, unsigned want)
{
    unsigned done = 0, bad = 0;
    for (unsigned guard = 0; done < want && guard < want * 60; guard++) {
        memset(orig, 0, sizeof *orig);
        make_state(orig);
        memcpy(ref, orig, sizeof *orig); memcpy(t, orig, sizeof *orig);
        if (!run(t, 1)) continue;                                    /* a case the native takes when the match is right */
        done++;
        run(ref, 0);
        for (int v = 0; v < 3; v++) {
            memcpy(t, orig, sizeof *orig);
            SET_NATIVE(1); t->tramp_fn = 0; g_h_stop = 1;
            const unsigned ran0 = rd_native_ran(), miss0 = rd_native_misses(AUD_LOOP);
            spu_lifted_fn f = rd_dispatch(t, RD_LSA + AUD_LOOP);
            rd_break(t, v, 322);
            f(t);
            int diff = memcmp(t->ls_store, ref->ls_store, SPU_LS_SIZE) != 0;
            for (int r = 0; r < 128; r++) diff |= memcmp(&t->gpr[r], &ref->gpr[r], 16) != 0;
            if (rd_native_ran() != ran0 || rd_native_misses(AUD_LOOP) == miss0 || diff) {
                if (bad++ < 5) fprintf(stderr, "NEGATIVE CONTROL FAILED (%s): native ran %u, misses +%u, result %s\n", rd_break_name[v],
                                       rd_native_ran() - ran0, rd_native_misses(AUD_LOOP) - miss0, diff ? "differs from the lifted one" : "same");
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
    const int check = argc > 3 && atoi(argv[3]) == 1;
    if (argc > 3 && atoi(argv[3]) == 2) {
        _mm_setcsr(0xE040u | 0x1F80u); setenv("PS3_NATIVE_AUD_FDN", "1", 1);
        rd_register_module(322, relocmod_0090ce80_spu_recomp_register);
        rd_native_enable(1);
        bench(cases); return 0; }
    _mm_setcsr(0xE040u | 0x1F80u);          /* RZ + FTZ + DAZ, exceptions masked */
    setenv("PS3_NATIVE_AUD_FDN", check ? "2" : "1", 1);        /* the mode is read from the environment by the native itself (aud_mode_from_env) */
    rd_register_module(322, relocmod_0090ce80_spu_recomp_register);          /* relocmods_register.c */
    /* the native registered itself from its constructor (aud_fdn_native.c, not excluded any more) into the engine's table */
    if (s_native_n != 2 || s_native[0].image_id != (int)AUD_IMAGE || s_native[0].addr != AUD_LOOP || s_native[1].image_id != (int)AUD_IMAGE ||
        s_native[1].addr != AUD_EXIT) {
        fprintf(stderr, "REGISTRATION: the native's constructor left %d table entries (want 2: image %u at 0x%X and 0x%X)\n", s_native_n, AUD_IMAGE, AUD_LOOP, AUD_EXIT);
        return 2;
    }
    rd_native_enable(1);
    if (check && !g_aud_check) { /* set when the mode is read: nothing has called the hook yet, so only the order matters below */ }
    spu_context* a = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    spu_context* b = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    if (!a || !b) return 2;
    unsigned long taken = 0, declined = 0, bad = 0, passes_native = 0, bypass = 0, taken_pr[P_NPROF] = { 0 };
    for (unsigned long c = 0; c < cases; c++) {
        memset(a, 0, sizeof *a);
        const uint32_t n = make_state(a);
        (void)n;
        memcpy(b, a, sizeof *a);
        const unsigned long long before = s_st.passes, bchk = s_st.bad;
        run(a, 0);
        const int h = run(b, check ? 2 : 1);
        if (h) { taken++; taken_pr[g_case.pr]++; passes_native += (unsigned long)(s_st.passes - before); } else declined++;
        int diff = 0;
        for (int r = 0; r < 128 && !diff; r++) if (memcmp(&a->gpr[r], &b->gpr[r], 16)) { diff = 1 + r; }
        const int lsd = memcmp(a->ls_store, b->ls_store, SPU_LS_SIZE) != 0;
        if (diff || lsd || a->pc != b->pc || s_st.bad != bchk) {
            if (bad++ < 5) {
                fprintf(stderr, "case %lu DIFFER: reg %d, store %s, pc %x/%x, hook %d, check-bad %llu\n", c, diff - 1,
                        lsd ? "differs" : "same", a->pc, b->pc, h, s_st.bad - bchk);
                fprintf(stderr, "   n %u profile %d style %d ck %d  sp %x %x %x %x %x %x  cnt %x %x %x %x  state %08x %08x %08x %08x\n", g_case.n, g_case.pr, g_case.style, g_case.ck,
                        g_case.sp[0], g_case.sp[1], g_case.sp[2], g_case.sp[3], g_case.sp[4], g_case.sp[5], g_case.cs[0] + 8, g_case.cs[1] + 8, g_case.cs[2] + 8, g_case.cs[3] + 8,
                        b->gpr[86]._u32[0], b->gpr[86]._u32[1], b->gpr[86]._u32[2], b->gpr[86]._u32[3]);
                if (lsd) {
                    int shown = 0;
                    for (uint32_t i = 0; i < SPU_LS_SIZE && shown < 6; i++)
                        if (a->ls_store[i] != b->ls_store[i]) { fprintf(stderr, "   ls[%05X] lifted %02X native %02X\n", i, a->ls_store[i], b->ls_store[i]); shown++; }
                }
            }
        }
        (void)bypass;
    }
    printf("cases %lu: native took %lu (%lu passes), declined %lu, DIFFER %lu\n", cases, taken, passes_native, declined, bad);
    printf("taken by data profile: audio %lu, special %lu, huge %lu\n", taken_pr[P_AUDIO], taken_pr[P_SPECIAL], taken_pr[P_HUGE]);
    printf("native stats: calls %llu native %llu passes %llu; declines: passes %llu const %llu geom %llu coef %llu fpcr %llu range %llu",
           s_st.calls, s_st.native, s_st.passes, s_st.declined[DECL_PASSES], s_st.declined[DECL_CONST], s_st.declined[DECL_GEOM],
           s_st.declined[DECL_COEF], s_st.declined[DECL_FPCR], s_st.declined[DECL_RANGE]);
    if (check) printf("; check: compared %llu differ %llu unverified %llu", s_st.cmp, s_st.bad, s_st.unver);
    printf("real dispatch: native table entries %d, misses %u\n", s_native_n, rd_native_misses(AUD_LOOP));
    if (!check && taken == 0) { fprintf(stderr, "REAL_DISPATCH: the native never ran (taken 0 of %lu cases)\n", cases); bad++; }
    if (!check) {   /* the engine's counter of calls a native took, against the native's own: they must agree and be nonzero */
        if (rd_native_ran() != s_st.native || s_st.native == 0) { fprintf(stderr, "REAL_DISPATCH: g_spu_native_ran %u, the native's own count %llu\n", rd_native_ran(), s_st.native); bad++; }
        printf("g_spu_native_ran %u == native's own %llu\n", rd_native_ran(), s_st.native);
    } else if (!g_aud_check) { fprintf(stderr, "g_aud_check was not set in the check run\n"); bad++; }
    if (!check && cases >= 200 && taken < cases / 8) { fprintf(stderr, "REAL_DISPATCH: the native ran in only %lu of %lu cases through the engine's matcher\n", taken, cases); bad++; }
    if (!check && negative_controls(a, b, (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull), 200)) bad++;
    printf("\n%s\n", bad ? "RESULT: FAIL" : "RESULT: PASS");
    return bad ? 1 : 0;
}
