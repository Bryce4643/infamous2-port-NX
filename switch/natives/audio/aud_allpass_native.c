/* aud_allpass_native.c -- inFAMOUS 2 (BCES01143): the two all-pass loops of the reverb module relocmod_0090ce80, natively.
 * Switch build only (switch/natives/audio/); written for this port, not derived from another project.
 *
 * Where they are. relocmod_0090ce80 (image 322) is the four-line reverb whose 4-sample loop aud_fdn_native.c replaces. Beside it, function 0x16D8
 * runs scalar loops over the delay memory that the profiles of runs 91 and 92 show next: loop 1 (lifted lines 5683..5724 of the run-91 lift,
 * label loc_00003428) 1.3% of the audio thread's samples, loop 2 (label loc_00003278) 0.7% (run 91: 126 and 66 of 10,000), and loop 3 (label
 * loc_000022C0, 0.5%), which is loop 1's text with other registers (identical statement by statement after renaming r14 r15 r16 r17 -> r18 r20 r14 r101).
 *
 *   loops 1 and 3, per slot (loop 1: r14 walks the pair memory in steps of 8, r15 the single words in steps of 4, r16 counts to r17, r19 holds the coefficient block;
 *   loop 3: r18, r20, counter r14, end r101, the same r19):
 *       X = [r15];  W0 = [r14];  [r14] = X;  W1 = [r14 + 4];  c = [r19 + 12];  v = fma(fs(X, W1), c, W0);  [r14 + 4] = v;  [r15] = v
 *   loop 2, per slot (r13 walks the words up to r16; P1 = r100 + r15, P2 = r14: the same address in the lifted code, kept apart here as it keeps them):
 *       A = [r13];  B = [P1];  C = [P2 + 4];  D = [P2 + 8];  [P1] = A;  v = fma(D, C, fs(A, B));  [P2 + 4] = v;  [r13] = v;  (r13 += 4 while r16 >u r13)
 *   (the reads of a slot come before its stores in loop 2; in loop 1 the reads of W1 and c come after the first store; a word that hits the stored word
 *   is taken from the value just stored: the lifted quadword read-modify-write has no store between its load and its store, so it is a word store.)
 * Everything stored is a word insertion of word 0 of a float result (spu_fs_lean / spu_fma_lean: the host operation under FPCR round-toward-zero
 * + flush-to-zero with the exact lane function above FLT_MAX, as aud_float.h), so no other word of any register reaches the local store.
 *
 * How. The reverb loop's hand-over (aud_fdn_native.c): a hook at the head of each loop body (patch_lifted.py puts `(void)spu_native_entry(ctx, KEY);`
 * after the label) runs up to n - 1 of the n passes left, stopping before the first pass whose addresses it does not take, and returns; the lifted
 * code runs the pass it was about to run (at least the last) and leaves the loop with every temporary the lifted loop leaves. Carried by the
 * native: loop 1 r14 (+8 a pass), r15 (+4), r16 (+1), loop 2 r13 (+4), all four words (the lifted statements add to every word); the other registers
 * the loops write are written before they are read in a pass (liveness.py; the text hash AUD_ALLPASS_1_SHA / _2_SHA is checked by the lift step).
 * The replay test compares ALL registers, all words, and the whole local store after the loops: exact, nothing excused.
 *
 * What it declines (before a pass; nothing of it done): fewer than two passes to go (or over 2^20); a word read not word aligned or past the end of the
 * local store; a written word past the end; a FPCR other than round-toward-zero + flush-to-zero.
 *
 * PS3_NATIVE_AUD / PS3_NATIVE_AUD_ALLPASS: 1 (default) on, 0 off, 2 a check run: the hook runs all n passes on a copy of the local store, the lifted
 * loop runs, and the exit hook (0x3429 / 0x3279 / 0x22C1, only called when g_aud_allpass_check is set) compares the stores and the carried registers.
 * A stats line every 10 s and a line at the first native run. PS3_SPU_NATIVE=0 turns every native off. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "spu_context.h"
#include "spu_helpers.h"
#include "aud_common.h"
#include "aud_float.h"

int spu_native_register(int image_id, uint32_t addr, int (*fn)(spu_context*));

#define AP_IMAGE 322u            /* relocmod_0090ce80 in relocmods_register.c (lift_post.py checks it) */
#define AP_L1 0x3428u            /* loop 1's label */
#define AP_L2 0x3278u            /* loop 2's label */
#define AP_L1_EXIT 0x3429u       /* not code addresses: the keys of the check run's hooks after the loops */
#define AP_L2_EXIT 0x3279u
#define AP_L3 0x22C0u            /* loop 3's label (loop 1 with other registers) and its exit key */
#define AP_L3_EXIT 0x22C1u
#define AP_MAXN 0x100000u
/* the hash of each loop body's lifted text (blocktool.py digest of the statements from the label to the back-branch): patch_lifted.py compares it
 * with the lifted file and stops the lift if it differs */
#define AUD_ALLPASS_1_SHA "567b45b6420c3970"
#define AUD_ALLPASS_2_SHA "d98bdb36a2020de7"
#define AUD_ALLPASS_3_SHA "77fa737361edd270"

enum { DECL_PASSES = 0, DECL_ADDR, DECL_FPCR, DECL_STOP, DECL_N };
typedef struct { unsigned long long calls, native, passes, declined[DECL_N], cmp, bad, unver; } Stat;
static Stat s_st[3];                       /* [0] loop 1, [1] loop 2, [2] loop 3 */
static int s_mode = -1;
static AudLog s_log;
int g_aud_allpass_check;                   /* 1 in the check run: the exit hooks are only called then */
#define ADD(f, n) __atomic_fetch_add(&(f), (n), __ATOMIC_RELAXED)

static void stats(unsigned long long n)
{
    (void)n;
    for (int l = 0; l < 3; l++) {
        const Stat* s = &s_st[l];
        if (!s->calls) continue;
        fprintf(stderr, "[aud-allpass] 10s stats loop %d: %llu calls: native %llu (passes %llu), declined %llu (passes %llu, address %llu, fpcr %llu), stopped early %llu",
                l + 1, s->calls, s->native, s->passes, s->calls - s->native, s->declined[DECL_PASSES], s->declined[DECL_ADDR], s->declined[DECL_FPCR], s->declined[DECL_STOP]);
        if (s_mode == 2) fprintf(stderr, ", check: compared %llu, differ %llu, unverified %llu", s->cmp, s->bad, s->unver);
        fputc('\n', stderr);
    }
}

static int ap_mode(void)
{
    int m = __atomic_load_n(&s_mode, __ATOMIC_ACQUIRE);
    if (__builtin_expect(m < 0, 0)) {
        m = aud_mode_from_env("ALLPASS");
        int unset = -1;
        __atomic_store_n(&g_aud_allpass_check, m == 2, __ATOMIC_RELEASE);
        if (__atomic_compare_exchange_n(&s_mode, &unset, m, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            fprintf(stderr, "[aud-allpass] native all-pass loops of the reverb (image %u at 0x%X, 0x%X and 0x%X): %s\n", AP_IMAGE, AP_L1, AP_L2, AP_L3,
                    m == 2 ? "check run against the lifted loops" : m ? "on" : "off");
    }
    return m;
}

#define LS_OK_R(a) (((a) & 3u) == 0 && (a) <= SPU_LS_SIZE - 4u)
static inline uint32_t ld_after(const uint8_t* ls, uint32_t stored_addr, uint32_t stored, uint32_t addr) { return addr == stored_addr ? stored : aud_ld32(ls, addr); }

/* loop 1 on the store `ls`: the passes done (r14, r15, c = r19 + 12 as at the head of the first pass) */
static uint32_t loop1(uint8_t* ls, uint32_t r14, uint32_t r15, uint32_t r19, uint32_t nmax)
{
    uint32_t j = 0;
    for (; j < nmax; j++, r14 += 8, r15 += 4) {
        const uint32_t ca = r19 + 12u;
        if (!LS_OK_R(r14) || !LS_OK_R(r14 + 4u) || !LS_OK_R(r15) || !LS_OK_R(ca)) break;
        const uint32_t X = aud_ld32(ls, r15), W0 = aud_ld32(ls, r14);                     /* both loaded before the first store */
        const uint32_t W1 = ld_after(ls, r14, X, r14 + 4u), c = ld_after(ls, r14, X, ca);  /* both after it */
        const uint32_t v = aud_fma(aud_fs(X, W1), c, W0);
        aud_st32(ls, r14, X);
        aud_st32(ls, r14 + 4u, v);
        aud_st32(ls, r15, v);
    }
    return j;
}

/* loop 2: the passes done (r13 moves on by 4; P1 = r100 + r15, P2 = r14) */
static uint32_t loop2(uint8_t* ls, uint32_t r13, uint32_t P1, uint32_t P2, uint32_t nmax)
{
    uint32_t j = 0;
    for (; j < nmax; j++, r13 += 4) {
        if (!LS_OK_R(r13) || !LS_OK_R(P1) || !LS_OK_R(P2 + 4u) || !LS_OK_R(P2 + 8u)) break;
        const uint32_t A = aud_ld32(ls, r13), B = aud_ld32(ls, P1), C = aud_ld32(ls, P2 + 4u), D = aud_ld32(ls, P2 + 8u);   /* all four before the first store */
        const uint32_t v = aud_fma(D, C, aud_fs(A, B));
        aud_st32(ls, P1, A);
        aud_st32(ls, P2 + 4u, v);
        aud_st32(ls, r13, v);
    }
    return j;
}

/* the registers of the pair loops: loop 1 {pair, single, counter, end, coefficient block}, loop 3 (loop index 2) the same roles in other registers */
static const struct { int pair, single, cnt, end, coef; } k_role[2] = { { 14, 15, 16, 17, 19 }, { 18, 20, 14, 101, 19 } };
static uint32_t rw(const spu_context* c, int r) { return c->gpr[r]._u32[0]; }
static void add_all_lanes(spu_context* c, int r, uint32_t d) { for (int i = 0; i < 4; i++) c->gpr[r]._u32[i] += d; }

/* the passes left at the hook: loop 1 counts r16 up to r17; loop 2 steps r13 by 4 while r16 >u r13 (the body runs once before the test) */
static uint32_t passes_left(const spu_context* ctx, int loop)
{
    if (loop != 1) { const int v = loop == 2; return rw(ctx, k_role[v].end) - rw(ctx, k_role[v].cnt); }
    const uint32_t a = rw(ctx, 13), e = rw(ctx, 16);
    return e > a ? (e - a + 3u) >> 2 : 1u;
}

typedef struct { int valid, loop; uint32_t n, k, regs[3]; uint8_t* ls; } Shadow;      /* regs: loop 2 r13; the pair loops pair, single, counter */
static _Thread_local Shadow t_sh;

static int ap_hook(spu_context* ctx, int loop)
{
    const int m = ap_mode();
    if (!m) return 0;
    Stat* st = &s_st[loop];
    const unsigned long long call = __atomic_add_fetch(&st->calls, 1, __ATOMIC_RELAXED);
    if (aud_stats_due(&s_log, call)) stats(call);
    if (m == 2 && t_sh.valid) { if (t_sh.loop == loop) return 0; t_sh.valid = 0; }       /* (the lifted loop calls the hook at every pass: record once) */
    if (!aud_fp_ok()) { ADD(st->declined[DECL_FPCR], 1); return 0; }
    const uint32_t n = passes_left(ctx, loop);
    if (n < (m == 2 ? 1u : 2u) || n > AP_MAXN) { ADD(st->declined[DECL_PASSES], 1); return 0; }
    uint8_t* const ls = SPU_LS_BASE(ctx);
    uint32_t k;
    if (m == 2) {                                                  /* run all n passes on a copy; the exit hook compares */
        if (!t_sh.ls && !(t_sh.ls = (uint8_t*)malloc(SPU_LS_SIZE))) return 0;
        memcpy(t_sh.ls, ls, SPU_LS_SIZE);
        const int v = loop == 2;
        k = loop == 1 ? loop2(t_sh.ls, rw(ctx, 13), rw(ctx, 100) + rw(ctx, 15), rw(ctx, 14), n)
                      : loop1(t_sh.ls, rw(ctx, k_role[v].pair), rw(ctx, k_role[v].single), rw(ctx, k_role[v].coef), n);
        t_sh.valid = 1; t_sh.loop = loop; t_sh.n = n; t_sh.k = k;
        if (loop == 1) t_sh.regs[0] = rw(ctx, 13) + 4u * k;
        else { t_sh.regs[0] = rw(ctx, k_role[v].pair) + 8u * k; t_sh.regs[1] = rw(ctx, k_role[v].single) + 4u * k; t_sh.regs[2] = rw(ctx, k_role[v].cnt) + k; }
        return 0;
    }
    const int v = loop == 2;
    k = loop == 1 ? loop2(ls, rw(ctx, 13), rw(ctx, 100) + rw(ctx, 15), rw(ctx, 14), n - 1u)
                  : loop1(ls, rw(ctx, k_role[v].pair), rw(ctx, k_role[v].single), rw(ctx, k_role[v].coef), n - 1u);
    if (!k) { ADD(st->declined[DECL_ADDR], 1); return 0; }
    if (k < n - 1u) ADD(st->declined[DECL_STOP], 1);
    if (loop == 1) add_all_lanes(ctx, 13, 4u * k);
    else { add_all_lanes(ctx, k_role[v].pair, 8u * k); add_all_lanes(ctx, k_role[v].single, 4u * k); add_all_lanes(ctx, k_role[v].cnt, k); }
    ADD(st->native, 1);
    ADD(st->passes, k);
    if (aud_first_run(&s_log)) fprintf(stderr, "[aud-allpass] first native run: loop %d, %u of %u passes\n", loop + 1, k, n);
    return 1;
}

static int ap_exit(spu_context* ctx, int loop)
{
    if (ap_mode() != 2 || !t_sh.valid || t_sh.loop != loop) return 0;
    t_sh.valid = 0;
    Stat* st = &s_st[loop];
    if (t_sh.k != t_sh.n) { ADD(st->unver, 1); return 0; }
    int bad = 0;
    const int v = loop == 2;
    if (loop == 1) bad = rw(ctx, 13) != t_sh.regs[0];
    else bad = rw(ctx, k_role[v].pair) != t_sh.regs[0] || rw(ctx, k_role[v].single) != t_sh.regs[1] || rw(ctx, k_role[v].cnt) != t_sh.regs[2];
    const int ls_bad = memcmp(SPU_LS_BASE(ctx), t_sh.ls, SPU_LS_SIZE) != 0;
    ADD(st->cmp, 1);
    if (aud_first_run(&s_log)) fprintf(stderr, "[aud-allpass] first check run: loop %d, native and lifted compared (%u passes)\n", loop + 1, t_sh.n);
    if (bad || ls_bad) {
        const unsigned long long nb = __atomic_add_fetch(&st->bad, 1, __ATOMIC_RELAXED);
        if (nb <= 12) fprintf(stderr, "[aud-allpass] check DIFFER loop %d #%llu (%u passes): registers %s, local store %s\n", loop + 1, nb, t_sh.n, bad ? "differ" : "same", ls_bad ? "differs" : "same");
    }
    return 0;
}

int aud_ap1_hook(spu_context* ctx) { return ap_hook(ctx, 0); }
int aud_ap2_hook(spu_context* ctx) { return ap_hook(ctx, 1); }
int aud_ap3_hook(spu_context* ctx) { return ap_hook(ctx, 2); }
int aud_ap1_exit(spu_context* ctx) { return ap_exit(ctx, 0); }
int aud_ap2_exit(spu_context* ctx) { return ap_exit(ctx, 1); }
int aud_ap3_exit(spu_context* ctx) { return ap_exit(ctx, 2); }

__attribute__((constructor)) static void aud_allpass_register(void)
{
    spu_native_register((int)AP_IMAGE, AP_L1, aud_ap1_hook);
    spu_native_register((int)AP_IMAGE, AP_L2, aud_ap2_hook);
    spu_native_register((int)AP_IMAGE, AP_L3, aud_ap3_hook);
    spu_native_register((int)AP_IMAGE, AP_L1_EXIT, aud_ap1_exit);
    spu_native_register((int)AP_IMAGE, AP_L2_EXIT, aud_ap2_exit);
    spu_native_register((int)AP_IMAGE, AP_L3_EXIT, aud_ap3_exit);
}
