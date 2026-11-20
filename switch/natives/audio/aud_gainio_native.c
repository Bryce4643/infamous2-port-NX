/* aud_gainio_native.c -- inFAMOUS 2 (BCES01143): the two memory loops around the gain curve of relocmod_00905b00, natively.
 * Switch build only (switch/natives/audio/); written for this port, not derived from another project.
 *
 * NOT BUILT, NOT HOOKED: lift.sh / lift_post.py do not list it. It passes its replay test (exact state, all registers and the whole store), but the loops
 * have at most 8 slots (the stack buffer is 32 bytes), and at that size the hook's fixed cost eats the gain: 1.0-1.1x at 8 slots on the x86 host
 * (test_aud_gainio, mode 2). Kept with its test (run_test_gainio.sh) and the LOOPS table entry of patch_lifted.py as the record of why.
 *
 * Where they are. relocmod_00905b00 (image 318) function 0x30 handles the channels of a bus one at a time. For a channel it runs, around the
 * float block aud_gain_native.c replaces:
 *   loop A (lifted lines 1645..1673, label loc_000012B0, exit loc_00001328): a delay-line exchange and peak meter. For each of n slots k:
 *         x = [r17 + 4k]          (the sample the slot holds)           the slot's old sample goes to the stack buffer:  [r1 + 32 + 4k] = x
 *         p = [r13 + 4k]          (a pointer from the table at r1 + 64)  y = [p + r18]  (the new sample)  goes in:           [r17 + 4k] = y
 *         peak = max(peak, |y|)   (|y| = y & ~r24; the compare is spu_fcgt's, the select spu_selb's: word 0 of r20)
 *   loop C (lines 1906..1921, label loc_000014F8, exit loc_00001538): the same slots again after the gain r9 is known:
 *         p = [r13 + 4k];  v = stack buffer word k;  [p + r18] = r9 * v        (spu_fm_lean on word 0; the word is stored by an insertion)
 * Together with the lifted rest of the function they were about 1.2% of the audio thread's samples in runs 91 and 92 (lifted lines 1640..1679:
 * 91 of 828 function samples, plus loop C and the float slow paths loop C's multiply took: its second operand is a rotated quadword whose other
 * words are neighbouring samples).
 *
 * How. The same hand-over as the reverb loop (aud_fdn_native.c): a hook at the head of the loop body (switch/natives/audio/patch_lifted.py puts
 * `(void)spu_native_entry(ctx, KEY);` after the label) runs up to n - 1 of the n passes left, stopping before the first pass whose addresses it
 * does not take, and returns; the lifted code then runs the pass it was about to run (at least the last one) and leaves the loop with every temporary
 * the lifted loop leaves. What it hands over: the loop-carried registers only (the others are written before they are read in each pass:
 * checked by the hash of the loop text, which the lift step compares with AUD_GAINIO_A_SHA / AUD_GAINIO_C_SHA): loop A r10 (+4 a pass, all four
 * words), r11 (+1) and r20 (word 0 exact, words 1..3: the running maximum of the neighbouring words in the lifted code, left to the
 * lifted code keeps it: all four lanes of the running maximum are kept here too, so the state after the loop is exactly the lifted code's); loop C r7 (+4) and r8 (+1). The local store is written as the
 * lifted code writes it: the same words in the same order, each a word store (the lifted quadword read-modify-write has no store between its
 * load and its store, so it is a word store), the loads of a pass after the stores of the passes before.
 *
 * What it declines (before a pass, nothing of it done): fewer than two passes to go or more than 2^20; a word read (the slot, the table entry, the
 * sample at p + r18, loop C's stack word) not word aligned or reaching past the end of the local store; a written word past the end; a FPCR other
 * than round-toward-zero + flush-to-zero (loop C's multiply).
 *
 * PS3_NATIVE_AUD / PS3_NATIVE_AUD_GAINIO: 1 (default) on, 0 off, 2 a check run: the hook runs all n passes on a copy of the local store and keeps
 * the copy, the lifted loop runs, and the exit hook (0x12B1 / 0x14F9, only called when g_aud_gainio_check is set) compares the stores and the
 * registers the native owns. A stats line every 10 s and a line at the first native run. PS3_SPU_NATIVE=0 turns every native off. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "spu_context.h"
#include "spu_helpers.h"
#include "aud_common.h"
#include "aud_float.h"
#include "aud_ops.h"

int spu_native_register(int image_id, uint32_t addr, int (*fn)(spu_context*));

#define GIO_IMAGE 318u           /* relocmod_00905b00 in relocmods_register.c (lift_post.py checks it) */
#define GIO_A     0x12B0u        /* loop A's label */
#define GIO_C     0x14F8u        /* loop C's label */
#define GIO_A_EXIT 0x12B1u       /* not code addresses: the keys of the check run's hooks after the loops */
#define GIO_C_EXIT 0x14F9u
#define GIO_MAXN  0x100000u
/* the hash of the lifted text of each loop body (blocktool.py digest of the lean statements from the label to the back-branch): patch_lifted.py
 * compares it with the lifted file and stops the lift if it differs. */
#define AUD_GAINIO_A_SHA "e5dad0dc9f0acdc8"
#define AUD_GAINIO_C_SHA "579890b495c65c4f"

enum { DECL_NONE = -1, DECL_PASSES = 0, DECL_ADDR, DECL_FPCR, DECL_STOP, DECL_N };
typedef struct { unsigned long long calls, native, passes, declined[DECL_N], cmp, bad, unver; } Stat;
static Stat s_st[2];                       /* [0] loop A, [1] loop C */
static int s_mode = -1;
static AudLog s_log;
int g_aud_gainio_check;                    /* 1 in the check run: the exit hooks are only called then */
#define ADD(f, n) __atomic_fetch_add(&(f), (n), __ATOMIC_RELAXED)

static void stats(unsigned long long n)
{
    for (int l = 0; l < 2; l++) {
        const Stat* s = &s_st[l];
        if (!s->calls) continue;
        fprintf(stderr, "[aud-gainio] 10s stats loop %c: %llu calls: native %llu (passes %llu), declined %llu (passes %llu, address %llu, fpcr %llu), stopped early %llu",
                l ? 'C' : 'A', s->calls, s->native, s->passes, s->calls - s->native, s->declined[DECL_PASSES], s->declined[DECL_ADDR], s->declined[DECL_FPCR], s->declined[DECL_STOP]);
        if (s_mode == 2) fprintf(stderr, ", check: compared %llu, differ %llu, unverified %llu", s->cmp, s->bad, s->unver);
        fputc('\n', stderr);
    }
    (void)n;
}

static int gio_mode(void)
{
    int m = __atomic_load_n(&s_mode, __ATOMIC_ACQUIRE);
    if (__builtin_expect(m < 0, 0)) {
        m = aud_mode_from_env("GAINIO");
        int unset = -1;
        __atomic_store_n(&g_aud_gainio_check, m == 2, __ATOMIC_RELEASE);
        if (__atomic_compare_exchange_n(&s_mode, &unset, m, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            fprintf(stderr, "[aud-gainio] native slot loops of the channel gain (image %u at 0x%X and 0x%X): %s\n", GIO_IMAGE, GIO_A, GIO_C,
                    m == 2 ? "check run against the lifted loops" : m ? "on" : "off");
    }
    return m;
}

/* ---- the loops, on a local store `ls` (word loads/stores in the lifted code's order); each returns the passes done ---- */
#define LS_OK_R(a) (((a) & 3u) == 0 && (a) <= SPU_LS_SIZE - 4u)
static inline uint32_t st_addr(uint32_t a) { return a & ~3u; }                    /* a word insertion through cwx stores at the word below the address */

/* loop A: x = [r17 + off]; [(r1 + 32 + off) & ~3] = x; p = [r13 + off]; y = [p + r18]; [(r17 + off) & ~3] = y; and the peak, kept as the lifted code keeps it,
 * in all four lanes of r20: lane i = max over the passes of the word (ya / 4 + i) mod 4 of the quadword at ya & ~15 (rotqby by ya), with its sign bit
 * cleared through lane i of r24, under spu_fcgt's key order (r2 = fcgt(r8, r15); r20 = selb(r15, r8, r2)). `off` starts at r10 and moves on by 4.
 * A pass is validated before it is done (the reads that come after its first store are taken from the value just stored when they hit that word),
 * so a pass that is not taken has changed nothing. */
static inline uint32_t ld_after(const uint8_t* ls, uint32_t stored_addr, uint32_t stored, uint32_t addr) { return addr == stored_addr ? stored : aud_ld32(ls, addr); }
static uint32_t loopA(uint8_t* ls, uint32_t off, uint32_t r1, uint32_t r13, uint32_t r17, uint32_t r18, const uint32_t r24[4], uint32_t pk[4], uint32_t nmax)
{
    uint32_t j = 0;
    for (; j < nmax; j++, off += 4) {
        const uint32_t ax = r17 + off, sa = st_addr(r1 + 32u + off), ta = r13 + off;
        if (!LS_OK_R(ax) || sa > SPU_LS_SIZE - 4u || !LS_OK_R(ta)) break;
        const uint32_t x = aud_ld32(ls, ax);
        const uint32_t p = ld_after(ls, sa, x, ta);                           /* the table entry is read after the stack store */
        const uint32_t ya = p + r18;
        if (!LS_OK_R(ya) || (ya & ~15u) > SPU_LS_SIZE - 16u) break;
        const uint32_t qb = ya & ~15u, rot = (ya & 15u) >> 2;
        uint32_t w[4];
        for (int i = 0; i < 4; i++) w[i] = ld_after(ls, sa, x, qb + 4u * (uint32_t)i);
        const uint32_t y = w[rot];
        aud_st32(ls, sa, x);
        aud_st32(ls, st_addr(ax), y);
        for (int i = 0; i < 4; i++) {
            const uint32_t a = w[(rot + (uint32_t)i) & 3u] & ~r24[i];
            if (aud_fkey(a) > aud_fkey(pk[i])) pk[i] = a;
        }
    }
    return j;
}

/* loop C: p = [r13 + r7]; v = the word of the quadword at (r7 + 32 + r1) & ~15 that rotqby by r7 brings to word 0; [(p + r18) & ~3] = r9 * v.
 * `off` is r7 and moves on by 4. */
static uint32_t loopC(uint8_t* ls, uint32_t off, uint32_t r1, uint32_t r13, uint32_t r18, uint32_t gain, uint32_t nmax)
{
    uint32_t j = 0;
    for (; j < nmax; j++, off += 4) {
        const uint32_t ta = r13 + off, q = r1 + 32u + off;
        if (!LS_OK_R(ta) || q > SPU_LS_SIZE - 16u) break;
        const uint32_t va = (q & ~15u) + (off & 15u);                          /* the quadword at q & ~15, rotated by r7: word (off & 15) / 4 */
        const uint32_t p = aud_ld32(ls, ta), sa = st_addr(p + r18);
        if (p + r18 > SPU_LS_SIZE - 4u || va > SPU_LS_SIZE - 4u) break;
        aud_st32(ls, sa, aud_fm(gain, aud_ld32(ls, va)));
    }
    return j;
}

static uint32_t rw(const spu_context* c, int r) { return c->gpr[r]._u32[0]; }
static void add_all_lanes(spu_context* c, int r, uint32_t d) { for (int i = 0; i < 4; i++) c->gpr[r]._u32[i] += d; }

/* the check run's record: what the whole loop should leave (the local store with the loop run on it, the carried registers) */
typedef struct { int valid, loop; uint32_t n, k, r_a, r_b, peak[4]; uint8_t* ls; } Shadow;
static _Thread_local Shadow t_sh;

static int gio_hook(spu_context* ctx, int loop)
{
    const int m = gio_mode();
    if (!m) return 0;
    Stat* st = &s_st[loop];
    const unsigned long long call = __atomic_add_fetch(&st->calls, 1, __ATOMIC_RELAXED);
    if (aud_stats_due(&s_log, call)) stats(call);
    if (m == 2 && t_sh.valid) { if (t_sh.loop == loop) return 0; t_sh.valid = 0; }       /* (the lifted loop calls the hook at every pass: record once) */
    if (!aud_fp_ok()) { ADD(st->declined[DECL_FPCR], 1); return 0; }
    const uint32_t cnt_reg = loop ? 8 : 11, off_reg = loop ? 7 : 10;
    const uint32_t n = rw(ctx, 21) - rw(ctx, cnt_reg);
    if (m == 1 && n < 2) { ADD(st->declined[DECL_PASSES], 1); return 0; }
    if (n < 1 || n > GIO_MAXN) { ADD(st->declined[DECL_PASSES], 1); return 0; }
    uint8_t* const ls = SPU_LS_BASE(ctx);
    uint32_t peak[4] = { ctx->gpr[20]._u32[0], ctx->gpr[20]._u32[1], ctx->gpr[20]._u32[2], ctx->gpr[20]._u32[3] }, k;
    const uint32_t r24[4] = { ctx->gpr[24]._u32[0], ctx->gpr[24]._u32[1], ctx->gpr[24]._u32[2], ctx->gpr[24]._u32[3] };
    if (m == 2) {                                                  /* run all n passes on a copy; the exit hook compares */
        if (!t_sh.ls && !(t_sh.ls = (uint8_t*)malloc(SPU_LS_SIZE))) return 0;
        memcpy(t_sh.ls, ls, SPU_LS_SIZE);
        k = loop ? loopC(t_sh.ls, rw(ctx, off_reg), rw(ctx, 1), rw(ctx, 13), rw(ctx, 18), rw(ctx, 9), n)
                 : loopA(t_sh.ls, rw(ctx, off_reg), rw(ctx, 1), rw(ctx, 13), rw(ctx, 17), rw(ctx, 18), r24, peak, n);
        t_sh.valid = 1; t_sh.loop = loop; t_sh.n = n; t_sh.k = k; memcpy(t_sh.peak, peak, sizeof peak);
        t_sh.r_a = rw(ctx, off_reg) + 4u * k; t_sh.r_b = rw(ctx, cnt_reg) + k;
        return 0;
    }
    k = loop ? loopC(ls, rw(ctx, off_reg), rw(ctx, 1), rw(ctx, 13), rw(ctx, 18), rw(ctx, 9), n - 1u)
             : loopA(ls, rw(ctx, off_reg), rw(ctx, 1), rw(ctx, 13), rw(ctx, 17), rw(ctx, 18), r24, peak, n - 1u);
    if (!k) { ADD(st->declined[DECL_ADDR], 1); return 0; }
    if (k < n - 1u) ADD(st->declined[DECL_STOP], 1);
    add_all_lanes(ctx, off_reg, 4u * k);
    add_all_lanes(ctx, cnt_reg, k);
    if (!loop) for (int i = 0; i < 4; i++) ctx->gpr[20]._u32[i] = peak[i];
    ADD(st->native, 1);
    ADD(st->passes, k);
    if (aud_first_run(&s_log)) fprintf(stderr, "[aud-gainio] first native run: loop %c, %u of %u passes\n", loop ? 'C' : 'A', k, n);
    return 1;
}

static int gio_exit(spu_context* ctx, int loop)
{
    if (gio_mode() != 2 || !t_sh.valid || t_sh.loop != loop) return 0;
    t_sh.valid = 0;
    Stat* st = &s_st[loop];
    if (t_sh.k != t_sh.n) { ADD(st->unver, 1); return 0; }
    const uint32_t off_reg = loop ? 7 : 10, cnt_reg = loop ? 8 : 11;
    int bad = rw(ctx, off_reg) != t_sh.r_a || rw(ctx, cnt_reg) != t_sh.r_b;
    if (!loop) for (int i = 0; i < 4; i++) bad |= ctx->gpr[20]._u32[i] != t_sh.peak[i];
    const int ls_bad = memcmp(SPU_LS_BASE(ctx), t_sh.ls, SPU_LS_SIZE) != 0;
    ADD(st->cmp, 1);
    if (aud_first_run(&s_log)) fprintf(stderr, "[aud-gainio] first check run: loop %c, native and lifted compared (%u passes)\n", loop ? 'C' : 'A', t_sh.n);
    if (bad || ls_bad) {
        const unsigned long long nb = __atomic_add_fetch(&st->bad, 1, __ATOMIC_RELAXED);
        if (nb <= 12) fprintf(stderr, "[aud-gainio] check DIFFER loop %c #%llu (%u passes): registers %s, local store %s\n", loop ? 'C' : 'A', nb, t_sh.n, bad ? "differ" : "same", ls_bad ? "differs" : "same");
    }
    return 0;
}

int aud_gio_a_hook(spu_context* ctx) { return gio_hook(ctx, 0); }
int aud_gio_c_hook(spu_context* ctx) { return gio_hook(ctx, 1); }
int aud_gio_a_exit(spu_context* ctx) { return gio_exit(ctx, 0); }
int aud_gio_c_exit(spu_context* ctx) { return gio_exit(ctx, 1); }

__attribute__((constructor)) static void aud_gio_register(void)
{
    spu_native_register((int)GIO_IMAGE, GIO_A, aud_gio_a_hook);
    spu_native_register((int)GIO_IMAGE, GIO_C, aud_gio_c_hook);
    spu_native_register((int)GIO_IMAGE, GIO_A_EXIT, aud_gio_a_exit);
    spu_native_register((int)GIO_IMAGE, GIO_C_EXIT, aud_gio_c_exit);
}
