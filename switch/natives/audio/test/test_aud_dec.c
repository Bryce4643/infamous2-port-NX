/* test_aud_dec.c -- replay test of switch/natives/audio/aud_dec_native.c (the whole IMDCT / FFT function 0x3650 of the audio decoder,
 * relocmod_008f7300, image 314, generated from the lifted text by funcgen.py) against the lifted code, through the engine's own dispatch code (real_dispatch.h: lines of spu_channels.c, cut out
 * verbatim; the natives registered by their own constructor; the module resident in a context slot as a GET leaves it; the MERGED function 0x3650
 * found by spu_lifted_lookup, which sets code_base). The reference run is the same dispatch with the native table switched off.
 *
 * The whole function runs, entry to `bi $lr` (the hook sits at the head of the merged function, as on the console). The local store holds the module's own bytes
 * at the load address (the shuffle patterns, the twiddle table, the bit-reversal table: tools in module_image.py cut them out of the EBOOT), the data
 * buffer at r4, and noise elsewhere. Compared after a run: the whole 256 KB store and ALL 128 registers, all four words, pc and code_base. Nothing is excused.
 * Cases (style): 0 audio-range floats; 1 wide exponent range; 2 special words (exponent 255, denormals, -0, huge values) in the data; 3 zeros and ones;
 * 4 the size word with flag bits (|16, |1..3); 5 data that nearly overflows (results at FLT_MAX: the exact lean path); 6 the module's constants altered
 * in the store (the native must decline: result = lifted); 7 the data buffer placed over the module's constants and table (decline); 8 the same with the
 * constants restored after the data fill, so only the buffer-overlap test can decline (a native that ran here would read constants the function overwrote).
 *   test_aud_dec <cases> <seed> [mode]     mode 0 = replay + negative controls; 1 = the native's check run (PS3_NATIVE_AUD=2); 2 = benchmark
 * The module image: $AUD_DEC_IMAGE (a file of 0x8080 bytes, see run_test_dec.sh). */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <signal.h>
#include <sys/time.h>
#include <time.h>
#include <math.h>

#include "aud_dec_native.c"
#include "real_dispatch.h"

void relocmod_008f7300_spu_recomp_register(void);
extern int g_h_stop;
#define RD_LSA 0x10000u
#define RD_SPAN 0x8080u
#define FN_ADDR 0x3650u
#define BUF 0x20000u
#define SET_NATIVE(m) rd_native_enable(m)

static uint8_t g_image[RD_SPAN];
int g_aud_tabmul_check;      /* the lifted module also carries the table-gain loop's hooks (aud_tabmul_native.c): not run here, but they name this flag */

static uint64_t rs = 88172645463325252ull;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 16); }
static uint32_t rr(uint32_t lo, uint32_t hi) { return lo + rnd() % (hi - lo + 1); }
static int chance(int percent) { return (int)(rnd() % 100) < percent; }
static uint32_t f2u(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static float rfloat(float scale) { const float m = (float)(rnd() & 0xFFFFFF) / 16777216.0f; return (rnd() & 1 ? -m : m) * scale; }
static void put32(uint8_t* ls, uint32_t a, uint32_t v) { if ((uint64_t)a + 4 > SPU_LS_SIZE) return; v = __builtin_bswap32(v); memcpy(ls + a, &v, 4); }

enum { NSTYLES = 9 };
static const char* const style_name[NSTYLES] = { "audio range", "wide exponents", "special words", "zeros and ones", "flag bits in the size", "near overflow", "constants altered", "buffer over the tables", "buffer over intact constants" };
static struct { int style; uint32_t r3; int overlap; } g_case;

static uint32_t special_word(void)
{
    switch (rnd() % 8) {
    case 0: return 0x7F800000u | (rnd() & 0x807FFFFFu);          /* exponent 255 */
    case 1: return 0x7F7FFFFFu;
    case 2: return rnd() & 0x007FFFFFu;                          /* denormal */
    case 3: return 0x80000000u;
    case 4: return 0xFFFFFFFFu;
    case 5: return f2u(rfloat(1e38f));
    case 6: return f2u(rfloat(1e-37f));
    default: return rnd();
    }
}
static uint32_t data_word(int style)
{
    switch (style) {
    case 0: return f2u(rfloat(chance(10) ? 0.001f : 1.0f));
    case 1: { const int e = (int)rr(100, 154); return (rnd() & 0x807FFFFFu) | ((uint32_t)e << 23); }
    case 2: return chance(4) ? special_word() : f2u(rfloat(1.0f));
    case 3: return chance(50) ? 0u : (chance(50) ? 0x3F800000u : 0xBF800000u);
    case 5: return chance(60) ? f2u(rfloat(2.0e38f)) : f2u(rfloat(1.0f));
    case 6: case 7: case 8: return f2u(rfloat(1.0f));
    default: return f2u(rfloat(chance(5) ? 100.0f : 1.0f));
    }
}

static void make_state(spu_context* ctx, int force_style)
{
    memset(ctx, 0, sizeof *ctx);
    uint8_t* ls = ctx->ls_store;
    for (uint32_t i = 0; i < SPU_LS_SIZE; i += 4) put32(ls, i, chance(50) ? rnd() : 0x5A5A5A5Au);
    for (int i = 0; i < 128; i++) for (int k = 0; k < 4; k++) ctx->gpr[i]._u32[k] = chance(30) ? 0xFFFFFFFFu * (rnd() & 1) : rnd();
    const int style = force_style >= 0 ? force_style : (int)(rnd() % NSTYLES);
    memcpy(ls + RD_LSA, g_image, RD_SPAN);                       /* the module's own constants, tables and (unused) code bytes */
    const uint32_t k = chance(70) ? rr(7, 11) : rr(6, 12);
    uint32_t n = 1u << k;
    if (style == 4) n |= chance(50) ? 16u : rr(1, 3);
    uint32_t buf = BUF + (chance(5) ? 16u * rr(1, 4) : 0u);
    if (style == 7) buf = RD_LSA + rr(0x5000, 0x6800) & ~15u;
    if (style == 8) buf = RD_LSA + (0x3000u + 16u * rr(0, 0x280));
    for (uint32_t i = 0; i < 4u * (1u << k) + 64u; i += 4) put32(ls, buf + i, data_word(style));
    if (style == 8) memcpy(ls + RD_LSA + 0x5800, g_image + 0x5800, 0x400);   /* the constants intact again: the data fill did not reach them */
    if (style == 6) {                                            /* one pattern byte of the module's constants (the bit-reversal table or a shuffle quad) */
        static const uint32_t offs[] = { 0x5870, 0x58A0, 0x58F0, 0x5920, 0x5AD0, 0x5B10, 0x5BC0 };
        ls[RD_LSA + offs[rnd() % 7] + rr(0, 15)] ^= (uint8_t)(1u << rr(0, 7));
    }
    ctx->gpr[3]._u32[0] = n; ctx->gpr[4]._u32[0] = buf; ctx->gpr[5]._u32[0] = 0x3650u;
    ctx->gpr[79]._u32[0] = RD_LSA + 0x3650u;                     /* link register: code_base + 0x3650 (the `brsl` of 0x3648) */
    ctx->code_base = RD_LSA;
    ctx->gpr[0]._u32[0] = RD_LSA + 0x5C0u;
    ctx->host_depth = 1;
    rd_kernel_ids(ctx, 100, 0);                                  /* the audio SPURS kernel's image id, no resident overlay */
    rd_make_resident(ctx, rd_pick_slot(rnd()), 314, RD_LSA, RD_SPAN, 0x8F7300u);   /* the module resident, as a GET leaves it */
    g_case.style = style; g_case.r3 = n;
    g_case.overlap = (uint64_t)buf < (uint64_t)RD_LSA + 0x7100 && (uint64_t)buf + 4ull * n + 0x400 > (uint64_t)RD_LSA + 0x5800;   /* the native's own overlap rule */
}

static sigjmp_buf s_jb;
static void on_alarm(int s) { (void)s; siglongjmp(s_jb, 1); }

/* 0 = returned, 1 = did not return in time */
static int run(spu_context* c, int native, unsigned ms)
{
    SET_NATIVE(native); g_h_stop = 1; c->tramp_fn = 0;
    spu_lifted_fn f = rd_dispatch(c, RD_LSA + FN_ADDR);              /* spu_lifted_lookup: slot -> spu_lookup(pc - lsa, 314), code_base = lsa */
    if (!f) { fprintf(stderr, "REAL_DISPATCH: spu_lifted_lookup found no function for pc 0x%X\n", RD_LSA + FN_ADDR); abort(); }
    if (c->code_base != RD_LSA) { fprintf(stderr, "REAL_DISPATCH: code_base 0x%X after dispatch\n", c->code_base); abort(); }
    struct itimerval it = { { 0, 0 }, { ms / 1000, (ms % 1000) * 1000 } };
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = on_alarm; sigaction(SIGALRM, &sa, 0);
    int hung = 0;
    if (sigsetjmp(s_jb, 1) == 0) { setitimer(ITIMER_REAL, &it, 0); f(c); } else hung = 1;
    struct itimerval off = { { 0, 0 }, { 0, 0 } }; setitimer(ITIMER_REAL, &off, 0);
    return hung;
}

static int same_result(const spu_context* a, const spu_context* b, int* reg)
{
    for (int r = 0; r < 128; r++) if (memcmp(&a->gpr[r], &b->gpr[r], 16)) { *reg = r; return 0; }
    if (memcmp(a->ls_store, b->ls_store, SPU_LS_SIZE)) { *reg = -2; return 0; }
    if (a->pc != b->pc || a->code_base != b->code_base) { *reg = -3; return 0; }
    return 1;
}

static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }

static void bench(unsigned long reps)
{
    spu_context* master = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    spu_context* work = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    static const int ks[] = { 7, 8, 9, 10, 11, 12 };
    for (unsigned q = 0; q < sizeof ks / sizeof ks[0]; q++) {
        make_state(master, 0);
        const uint32_t n = 1u << ks[q];
        master->gpr[3]._u32[0] = n;
        for (uint32_t i = 0; i < 4u * n; i += 4) put32(master->ls_store, BUF + i, f2u(0.001f * (float)((int)(i * 2654435761u >> 20) % 2001 - 1000)));
        master->gpr[4]._u32[0] = BUF;
        double best[2] = { 1e30, 1e30 };
        for (int mode = 0; mode < 2; mode++)
            for (unsigned long r = 0; r < reps; r++) {
                memcpy(work, master, sizeof *work);
                SET_NATIVE(mode); g_h_stop = 1; work->tramp_fn = 0;
                spu_lifted_fn f = rd_dispatch(work, RD_LSA + FN_ADDR);
                const uint64_t t0 = now_ns();
                f(work);
                const double d = (double)(now_ns() - t0);
                if (d < best[mode]) best[mode] = d;
            }
        printf("N = %5u floats: lifted best %9.0f ns | native best %9.0f ns | %.2fx\n", n, best[0], best[1], best[0] / best[1]);
    }
}

static unsigned long long total_native(void) { return t_st.native; }

static int negative_controls(spu_context* orig, spu_context* ref, spu_context* t, unsigned want)
{
    unsigned done = 0, bad = 0;
    for (unsigned guard = 0; done < want && guard < want * 60; guard++) {
        make_state(orig, -1);
        memcpy(ref, orig, sizeof *orig); memcpy(t, orig, sizeof *orig);
        const unsigned long long nb = total_native();
        if (run(t, 1, 4000) || total_native() == nb) continue;
        done++;
        run(ref, 0, 4000);
        for (int v = 0; v < 3; v++) {
            memcpy(t, orig, sizeof *orig);
            SET_NATIVE(1); t->tramp_fn = 0; g_h_stop = 1;
            const unsigned ran0 = rd_native_ran(), miss0 = rd_native_misses(DEC_KEY);
            spu_lifted_fn f = rd_dispatch(t, RD_LSA + FN_ADDR);
            rd_break(t, v, 314);
            f(t);
            int reg = 0;
            const int same = same_result(t, ref, &reg) || v == 0 && 0;
            const unsigned miss1 = rd_native_misses(DEC_KEY);
            /* v 0 changes code_base after the dispatch: the lifted function still runs (it reads code_base for its constants, so the
             * result may differ from the reference's: only the native's absence is asserted there), v 1 and 2 leave code_base alone */
            if (rd_native_ran() != ran0 || miss1 == miss0 || (v != 0 && !same)) {
                if (bad++ < 5) fprintf(stderr, "NEGATIVE CONTROL FAILED (%s): native ran %u, misses +%u, result %s\n", rd_break_name[v], rd_native_ran() - ran0, miss1 - miss0, same ? "same" : "differs from the lifted one");
            }
        }
    }
    printf("negative controls (real matcher, broken image match): %u cases x 3 breaks, FAILED %u\n", done, bad);
    return bad != 0 || done < want / 2;
}

int main(int argc, char** argv)
{
    const unsigned long cases = argc > 1 ? strtoul(argv[1], 0, 0) : 2000;
    rs ^= (argc > 2 ? strtoull(argv[2], 0, 0) : 1) * 0x9E3779B97F4A7C15ull;
    const int mode = argc > 3 ? atoi(argv[3]) : 0;
    const int only = argc > 4 ? atoi(argv[4]) : -1;
    const char* img = getenv("AUD_DEC_IMAGE");
    FILE* f = img ? fopen(img, "rb") : NULL;
    if (!f || fread(g_image, 1, RD_SPAN, f) != RD_SPAN) { fprintf(stderr, "AUD_DEC_IMAGE: cannot read %u bytes of the module image from %s\n", RD_SPAN, img ? img : "(unset)"); return 2; }
    fclose(f);
    _mm_setcsr(0xE040u | 0x1F80u);
    setenv("PS3_NATIVE_AUD_DEC", mode == 1 ? "2" : "1", 1);        /* the mode is read from the environment by the native itself */
    rd_register_module(314, relocmod_008f7300_spu_recomp_register);          /* relocmods_register.c */
    /* the native's own constructor must have registered exactly its keys (the hook and the check run's exit hook) */
    if (s_native_n != 2 || s_native[0].addr != DEC_KEY || s_native[1].addr != DEC_KEY + 1u) {
        fprintf(stderr, "REGISTRATION: the constructor left %d table entries (want 2: 0x%X and 0x%X)\n", s_native_n, DEC_KEY, DEC_KEY + 1u); return 2;
    }
    rd_native_enable(1);
    if (mode == 2) { bench(cases); return 0; }
    spu_context* a = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    spu_context* b = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    unsigned long overlap_ran = 0, taken = 0, bad = 0, hang_ref = 0, hang_nat = 0, by_style[NSTYLES] = { 0 }, by_style_taken[NSTYLES] = { 0 };
    for (unsigned long c = 0; c < cases; c++) {
        make_state(a, only);
        memcpy(b, a, sizeof *a);
        const unsigned long long cb = t_st.bad;
        const unsigned long long nb = total_native();
        const int ha = run(a, 0, 4000);
        const int hb = run(b, 1, 4000);
        by_style[g_case.style]++;
        if (total_native() != nb) { taken++; by_style_taken[g_case.style]++; if (mode == 0 && g_case.overlap) { overlap_ran++; if (overlap_ran <= 3) fprintf(stderr, "case %lu: the native ran with the buffer over the module's tables (style %d)\n", c, g_case.style); } }
        if (ha) hang_ref++;
        if (hb) hang_nat++;
        int reg = 0;
        if (ha != hb || (!ha && !same_result(a, b, &reg)) || t_st.bad != cb) {
            if (bad++ < 6) {
                fprintf(stderr, "case %lu DIFFER: hang lifted %d native %d, reg %d, style %d (%s) r3 %u, check-bad %llu\n", c, ha, hb, reg, g_case.style, style_name[g_case.style], g_case.r3, t_st.bad - cb);
                if (reg >= 0 && !ha && !hb) fprintf(stderr, "   r%d lifted %08X %08X %08X %08X native %08X %08X %08X %08X\n", reg, a->gpr[reg]._u32[0], a->gpr[reg]._u32[1], a->gpr[reg]._u32[2], a->gpr[reg]._u32[3],
                                                    b->gpr[reg]._u32[0], b->gpr[reg]._u32[1], b->gpr[reg]._u32[2], b->gpr[reg]._u32[3]);
                int shown = 0;
                for (uint32_t i = 0; reg == -2 && !ha && !hb && i < SPU_LS_SIZE && shown < 6; i++)
                    if (a->ls_store[i] != b->ls_store[i]) { fprintf(stderr, "   ls[%05X] lifted %02X native %02X\n", i, a->ls_store[i], b->ls_store[i]); shown++; }
            }
        }
    }
    if (overlap_ran) bad++;
    printf("cases %lu: native took a hand-over in %lu, DIFFER %lu, lifted hung %lu, native hung %lu\n", cases, taken, bad, hang_ref, hang_nat);
    printf("by style (cases / with a hand-over):");
    for (int i = 0; i < NSTYLES; i++) printf(" [%d %s] %lu/%lu", i, style_name[i], by_style[i], by_style_taken[i]);
    printf("\n");
    printf("native: calls %llu native %llu; declined: constants %llu buffer %llu fpcr %llu", t_st.calls, t_st.native, t_st.declined[DECL_PAT], t_st.declined[DECL_OVERLAP], t_st.declined[DECL_FPCR]);
    if (mode == 1) printf("; check: compared %llu differ %llu", t_st.cmp, t_st.bad);
    printf("\n");
    unsigned long long own = total_native();
    printf("real dispatch: native table entries %d, misses %u\n", s_native_n, rd_native_misses(DEC_KEY));
    if (mode == 0) {
        if (taken == 0) { fprintf(stderr, "REAL_DISPATCH: the native never ran (taken 0 of %lu cases)\n", cases); bad++; }
        if (rd_native_ran() != own) { fprintf(stderr, "REAL_DISPATCH: g_spu_native_ran %u, the natives' own count %llu\n", rd_native_ran(), own); bad++; }
        printf("g_spu_native_ran %u == natives' own %llu\n", rd_native_ran(), own);
    } else if (!g_aud_dec_check || t_st.cmp == 0) { fprintf(stderr, "check run: g_aud_dec_check %d, compared %llu\n", g_aud_dec_check, t_st.cmp); bad++; }
    if (mode == 0 && negative_controls(a, b, (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull), 100)) bad++;
    printf("%s\n", bad ? "RESULT: FAIL" : "RESULT: PASS");
    return bad ? 1 : 0;
}
