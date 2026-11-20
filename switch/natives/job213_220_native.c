/* job213_220_native.c -- inFAMOUS 2 (BCES01143): the culling loop of the collision-query tree walk shared by SPU job modules 213
 * (jobmod_8fd02a060da4_ef430, box queries; walk 0x103B8) and 220 (jobmod_cbb4b5c85d75_e59f8, ray queries; walk 0x6C64, entered through
 * 0x6BA0 and 0x6C44, which do its prologue). Switch build
 * only (switch/natives/); written for this port. The two modules are one library compiled twice: the loop below is the same lifted
 * text in both, register for register (switch/natives/enemy/patch_cull.py checks that, and writes both hooks).
 *
 * What the loop is. The walk pops a tree node (switch/natives/enemy/patch_cull.py documents the lifted labels) whose header quad sits
 * at sp+0x50: word 0 the entry count n, word 1 the address of the entries, word 2 a matrix index offset, word 3 the matrix table. An
 * entry is 32 bytes: two quads, the lanes 0..2 of the first the box minimum, of the second the maximum (x, y, z as SPU floats); lane 3
 * of the first carries the entry's type (byte 12), its matrix index (byte 13) and its child index (bytes 14, 15). The loop does, for
 * entry i = 0 .. n-1:
 *   matrix byte 13 < 0 (as a signed byte): the box is the two quads as they are;
 *   else the box is moved by a 3x4 matrix, rows R0 R1 R2 R3 at (idx << 6) + word 3 of the header, idx = byte 13 (0..127):
 *       c = (min + max) * 0.5   h = max - c   (lane by lane)
 *       centre' = R0 * cx + R1 * cy + R2 * cz + R3     (a multiply, two multiply-adds, an add)
 *       half'   = |R1| * hy + |R0| * hx + |R2| * hz    (a multiply, two multiply-adds, in that order)
 *       box = [centre' - half', centre' + half']
 *   and where (r87 & r88) != 0 a second matrix, idx + word 2 of the header, is applied to the same c and h the same way and the
 *   box becomes the union of the two (the larger maxima, the smaller minima);
 *   then the box is tested against the query (r86 = minimum, r84 = maximum, r83 = the word the test takes as the minimum's lane 3):
 *   it passes when every lane of (query max > box min) and of (box max > query min) holds, lane 3 of the box being its lane 2 again.
 *   A box that passes is a candidate: the walk then looks at the entry's type and acts on it (stores, calls, a game callback); a box
 *   that does not pass costs nothing but the registers: the loop goes on at i + 1, and leaves when i + 1 == n.
 * That second case is 112 lifted statements, about 70% of which are float helper calls, per entry that is skipped, and most
 * entries are. The native is a FAST-FORWARD hook in the loop head (spu_native_entry(ctx, head), the key being the head label's address): it sits
 * right after the branch that sends an entry WITHOUT a matrix straight to the box test, so it is called only for the entries with a matrix (the lifted
 * code takes about 120 aarch64 instructions for an entry it only compares, 400-600 with a matrix; a call costs about 250). It
 * evaluates the entries i, i+1, ... natively and leaves r81 (the loop index, a splat) at the first entry it cannot skip: a candidate, or an
 * entry whose floats are outside what it models. The lifted code then runs that entry from the loop head, exactly as if the loop had
 * arrived there. Two hand-overs skip even that: (a) a CANDIDATE at j: the registers an iteration writes up to its box test that are live at the hit
 * path's first label (liveness.py, 0x10718 / 0x6F00) are r81 and r80, so the native sets r81 = j and r80 = (j << 5) + the header quad rotated by a
 * word (what the iteration leaves; the callees spill r80 to the stack, so it must be exact) and returns 3, and the hook is `goto <hit path>`: the
 * lifted code does not evaluate the box again. (b) EVERY entry up to n - 1 skipped: the loop is over; r80 is the only register live at the loop's
 * exit label (0x10828 / 0x7010) that those iterations write; the native sets it as for the last iteration and returns 2, and the hook is `goto <exit>`.
 * PS3_NATIVE_COL_JUMP=0 turns both off (the lifted code then runs the candidate, or the last entry and the exit, itself).
 * The two hand-overs rest on one more reading of the lifted text than the head hook does: the game callback the walk calls (an indirect call, once
 * per hit budget) takes its four arguments r3..r6 (the call site sets exactly those), not the stale r7..r10 of an entry's box computation.
 *
 * Why that is exact. (1) The skipped iterations store nothing and write no memory (liveness.py: no store on the skipped path), so
 * the local store is untouched. (2) The registers: the skipped iterations write r2..r22, r25..r54, ... (74 registers and one
 * local), and of them only r81 is live at the loop head (switch/natives/enemy/liveness.py: the registers read before written on any
 * path from the head, calls taken as reading what their callees read, an indirect call as reading r3..r10, a return as reading r0,
 * r1, r3, r80..r127: r0 r1 r23 r81 r82..r127). So after the fast-forward every register that any later statement can read is as the
 * lifted loop would have left it: r81 is the new index, the rest were not written by the skipped iterations or are dead.
 * (3) Whether an entry is skipped is a function of the local store, r1, r23, r81..r88 and nothing else (the same liveness run lists
 * the path's inputs: r1 r23 r81 r82 r83 r84 r86 r87 r88). The decision the native makes for an entry must be the lifted one. It
 * computes the same floats in the same order with the host's float operations under FPCR round-toward-zero + flush-to-zero (what
 * the SPU's lean helpers rely on too, spu_helpers.h spu__arz_*), and only where those operations equal the SPU's: every float it
 * reads and every product, sum and difference below stays below 2^128 in magnitude (so no operation can overflow into the
 * exponent 255, which the SPU treats as a number and the host as Inf/NaN) -- guaranteed by taking an entry only when each input
 * float (the box lanes 0..2, the four matrix rows' lanes 0..2) is below 2^60 in magnitude: the largest value then is 4 * 2^60 *
 * 2^62 < 2^125. A box that is used as it is (matrix byte < 0) only needs no exponent 255. The query registers must not hold exponent
 * 255 either (declined for the whole call). A sign of a zero never reaches the decision (the comparisons read -0 as 0, as the SPU's
 * flushing compare does; a denormal is a zero on both sides: FPCR.FZ for the operations, an explicit flush where a loaded value is
 * compared as it is). The rest -- the shuffles, the selects, the byte tests -- is integer.
 * An entry that the model does not cover ends the fast-forward AT that entry: the lifted code runs it, then the next call of the hook
 * goes on after it.
 *
 * Declines (nothing written, the lifted loop runs): FPCR is not RZ + FZ (aarch64), r81 is not a splat, r82 is not the shuffle
 * pattern the loop assumes, the query registers hold exponent 255. Each is counted and printed.
 *
 * PS3_NATIVE_J213 / PS3_NATIVE_J220: 1 (default) on, 0 off (the lifted code), 2 a CHECK RUN: every call runs the model, and the
 * lifted loop itself (a twin of its statements, switch/natives/enemy/patch_cull.py puts it in the lifted module: it runs on the real
 * context, registers saved and restored, it has no stores) from the same state: the index it stops at must be the model's (equal
 * where the model stopped on a candidate or the last entry, not beyond it where the model stopped on an entry it does not model),
 * and a second run of the twin up to the model's index must leave every register that is live at the loop head as the model
 * leaves them. In a check run nothing is skipped (the lifted loop is what stays). PS3_SPU_NATIVE=0 turns every native rewrite off.
 * Log: one line on the first call of a module; every 10 s per SPU thread (read on every 1024th call): calls, fast-forwards, entries
 * skipped, why they stopped, declines, in a check run compared / differ; a difference prints (the first 12). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <pthread.h>

#ifdef COL_NEON_SHIM
#include "enemy_neon_x86.h"
#endif
#include "spu_context.h"
#include "spu_helpers.h"

int spu_native_register(int image_id, uint32_t addr, int (*fn)(spu_context*));

/* the twins of the lifted loops (generated into the lifted modules by patch_cull.py): they run the lifted statements from the loop
 * head from the context's registers, with no stores, and return 1 at the first candidate (before its code), 2 at the loop's exit,
 * 3 when r81 reaches `limit` at the head (after at least one entry) */
extern int jobmod_8fd02a060da4_ef430_cull_twin(spu_context* ctx, uint32_t limit);
extern int jobmod_cbb4b5c85d75_e59f8_cull_twin(spu_context* ctx, uint32_t limit);

#define J213_IMAGE 213          /* jobmod_8fd02a060da4_ef430 (jobmods_register.c) */
#define J220_IMAGE 220          /* jobmod_cbb4b5c85d75_e59f8 */
enum { M213 = 0, M220, MOD_N };
static const struct { int image; uint32_t head; const char* tag; const char* env; const char* walk;
                      int (*twin)(spu_context*, uint32_t); } k_mod[MOD_N] = {
    { J213_IMAGE, 0x105B8u, "j213", "PS3_NATIVE_J213", "0x103B8", jobmod_8fd02a060da4_ef430_cull_twin },   /* jobmod_8fd02a060da4_ef430 */
    { J220_IMAGE, 0x6DA0u,  "j220", "PS3_NATIVE_J220", "0x6C64",  jobmod_cbb4b5c85d75_e59f8_cull_twin },   /* jobmod_cbb4b5c85d75_e59f8 */
};
/* the register file lanes the loop head reads (liveness.py output, the same for both): r0 r1 r23 r81 r82..r127 */
static int live_at_head(int r) { return r == 0 || r == 1 || r == 23 || r >= 81; }

/* ---------------------------------------------------------------------------------- quads */
typedef uint32x4_t V;
static inline V W_(u128 x) { return vld1q_u32(x._u32); }
static inline V LQ(const uint8_t* ls, uint32_t a) { return vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(ls + (a & (SPU_LS_MASK & ~0xFu))))); }
#define K_(x) vdupq_n_u32(x)
#define FV_(v) vreinterpretq_f32_u32(v)
#define UV_(v) vreinterpretq_u32_f32(v)
#define ALW static inline __attribute__((always_inline))
#if defined(__aarch64__)
#define OPAQUE_(v) __asm__("" : "+w"(v))
#else
#define OPAQUE_(v) __asm__("" : "+x"(v))
#endif

#define BOUND   0x5D800000u     /* 2^60: every float the transform path reads (lanes 0..2) must be below this in magnitude */
#define EXP255  0x7F800000u

static const uint32_t k_lane012[4] = { 0x7FFFFFFFu, 0x7FFFFFFFu, 0x7FFFFFFFu, 0u };   /* magnitude bits of lanes 0..2 */
static const uint32_t k_exp012[4]  = { EXP255, EXP255, EXP255, 0u };

/* a float as the SPU's compare and operations read it: a denormal is a zero (the lean helpers' flush) */
ALW V flush_(V x) { return vbicq_u32(x, vceqzq_u32(vandq_u32(x, K_(EXP255)))); }
/* the operations of the model: the host's, with the compiler kept from folding them at compile time (it would round to nearest) */
ALW V fadd_(V a, V b) { float32x4_t f = FV_(a); OPAQUE_(f); return UV_(vaddq_f32(f, FV_(b))); }
ALW V fsub_(V a, V b) { float32x4_t f = FV_(a); OPAQUE_(f); return UV_(vsubq_f32(f, FV_(b))); }
ALW V fmul_(V a, V b) { float32x4_t f = FV_(a); OPAQUE_(f); return UV_(vmulq_f32(f, FV_(b))); }

/* centre' = R0 * c.x + R1 * c.y + R2 * c.z + R3 ; half' = |R1| * h.y + |R0| * h.x + |R2| * h.z   (the loop's order of operations) */
ALW void apply_(V r0, V r1, V r2, V r3, V c, V h, V* mx, V* mn)
{
    const V ab = K_(0x7FFFFFFFu);
    float32x4_t f = FV_(r0); OPAQUE_(f);
    float32x4_t t = vmulq_laneq_f32(f, FV_(c), 0);                                  /* fm(R0, splat cx) */
    t = vfmaq_laneq_f32(t, FV_(r1), FV_(c), 1);                                     /* fma(R1, splat cy, t) */
    t = vfmaq_laneq_f32(t, FV_(r2), FV_(c), 2);                                     /* fma(R2, splat cz, t) */
    const V cc = fadd_(UV_(t), r3);                                                 /* fa(t, R3) */
    float32x4_t g = FV_(vandq_u32(r1, ab)); OPAQUE_(g);
    float32x4_t u = vmulq_laneq_f32(g, FV_(h), 1);                                  /* fm(splat hy, |R1|) */
    u = vfmaq_laneq_f32(u, FV_(vandq_u32(r0, ab)), FV_(h), 0);                      /* fma(splat hx, |R0|, u) */
    u = vfmaq_laneq_f32(u, FV_(vandq_u32(r2, ab)), FV_(h), 2);                      /* fma(splat hz, |R2|, u) */
    *mx = fadd_(cc, UV_(u));                                                        /* fa(cc, half) */
    *mn = fsub_(cc, UV_(u));                                                        /* fs(cc, half) */
}

/* ---------------------------------------------------------------------------------- the fast-forward */
enum { STOP_CAND = 0, STOP_EXIT, STOP_BOUND, STOP_N };      /* exit: every entry to n - 1 is skipped */
enum { DECL_FPCR = 0, DECL_REGS, DECL_QUERY, DECL_N };
#define SCAN_CAP 65536u         /* entries one call looks at at most (a garbage count must not hold a thread: the lifted loop would take as long) */

/* What the entries of one node share: the header quad's words, whether the second matrix applies, the query as the test reads it. */
typedef struct { uint32_t base, idx2, mbase; int two; V qmin, qmax; } NodeCtx;

/* The node at sp+0x50 and the registers the loop reads. 1, or 0 with *why (nothing computed that matters). */
static int node_setup(const spu_context* ctx, NodeCtx* nc, int* why)
{
    const u128* g = ctx->gpr;
    const uint32_t i0 = g[81]._u32[0];
    if (!vminvq_u32(vceqq_u32(W_(g[81]), K_(i0))) || !vminvq_u32(vceqq_u32(W_(g[82]), K_(0x00010203u)))) { *why = DECL_REGS; return 0; }   /* r81 a splat; r82 the shufb splat pattern */
    /* the query as the test reads it: r86 lanes 0..2 and r83 word 0 as the minimum, r84 lanes 0..2 and r84 lane 2 again as the maximum */
    V qmin = W_(g[86]); qmin = vsetq_lane_u32(g[83]._u32[0], qmin, 3);
    V qmax = W_(g[84]); qmax = vcopyq_laneq_u32(qmax, 3, qmax, 2);
    if (vmaxvq_u32(vandq_u32(qmin, K_(EXP255))) == EXP255 || vmaxvq_u32(vandq_u32(qmax, K_(EXP255))) == EXP255) { *why = DECL_QUERY; return 0; }
    nc->qmin = flush_(qmin); nc->qmax = flush_(qmax);
    const V hdr = LQ(ctx->ls, g[1]._u32[0] + 0x50u);
    nc->base = vgetq_lane_u32(hdr, 1); nc->idx2 = vgetq_lane_u32(hdr, 2); nc->mbase = vgetq_lane_u32(hdr, 3);
    nc->two = (g[87]._u32[0] & g[88]._u32[0]) != 0;                                          /* the second matrix applies */
    return 1;
}

/* Entry i against the query: 1 = a candidate (the lifted code takes it), 0 = skipped, -1 = outside the model (the lifted code takes it). The box
 * (lanes as the test reads them) is given back when the result is 0 or 1. */
static inline int entry_test(const uint8_t* ls, const NodeCtx* nc, uint32_t i, V* obmin, V* obmax, unsigned* npath)
{
    const V m012 = vld1q_u32(k_lane012), e012 = vld1q_u32(k_exp012);
    const uint32_t e = (i << 5) + nc->base;
    const V qa = LQ(ls, e), qb = LQ(ls, e + 16u);
    V bmin, bmax;
    if (vgetq_lane_u32(qa, 3) & 0x00800000u) {                                                /* byte 13 < 0 as a signed byte: the box as it is */
        if (vmaxvq_u32(vandq_u32(qa, e012)) == EXP255 || vmaxvq_u32(vandq_u32(qb, e012)) == EXP255) return -1;
        bmin = flush_(qa); bmax = flush_(qb);
        if (npath) npath[0]++;
    } else {
        const uint32_t idx = (vgetq_lane_u32(qa, 3) >> 16) & 0x7Fu;                    /* byte 13 (0..127 here) */
        const uint32_t m1 = (idx << 6) + nc->mbase;
        const V r0 = LQ(ls, m1), r1 = LQ(ls, m1 + 16u), r2 = LQ(ls, m1 + 32u), r3 = LQ(ls, m1 + 48u);
        V mx = vmaxq_u32(vandq_u32(qa, m012), vandq_u32(qb, m012));
        mx = vmaxq_u32(mx, vmaxq_u32(vmaxq_u32(vandq_u32(r0, m012), vandq_u32(r1, m012)), vmaxq_u32(vandq_u32(r2, m012), vandq_u32(r3, m012))));
        V s0 = mx, s1 = mx, s2 = mx, s3 = mx;
        if (nc->two) {
            const uint32_t m2 = ((idx + nc->idx2) << 6) + nc->mbase;
            s0 = LQ(ls, m2); s1 = LQ(ls, m2 + 16u); s2 = LQ(ls, m2 + 32u); s3 = LQ(ls, m2 + 48u);
            mx = vmaxq_u32(mx, vmaxq_u32(vmaxq_u32(vandq_u32(s0, m012), vandq_u32(s1, m012)), vmaxq_u32(vandq_u32(s2, m012), vandq_u32(s3, m012))));
        }
        if (vmaxvq_u32(mx) >= BOUND) return -1;
        if (npath) npath[nc->two ? 2 : 1]++;
        const V cen = fmul_(fadd_(qa, qb), K_(0x3F000000u));                                  /* fm(fa(min, max), 0.5) */
        const V hal = fsub_(qb, cen);                                                         /* fs(max, c) */
        V mx1, mn1;
        apply_(r0, r1, r2, r3, cen, hal, &mx1, &mn1);
        if (nc->two) {
            V mx2, mn2;
            apply_(s0, s1, s2, s3, cen, hal, &mx2, &mn2);
            const V gmx = vcgtq_f32(FV_(mx1), FV_(mx2)), gmn = vcgtq_f32(FV_(mn1), FV_(mn2));
            bmax = vbslq_u32(gmx, mx1, mx2);                                                  /* the larger maxima */
            bmin = vbslq_u32(gmn, mn2, mn1);                                                  /* the smaller minima */
        } else { bmax = mx1; bmin = mn1; }
    }
    bmin = vcopyq_laneq_u32(bmin, 3, bmin, 2); bmax = vcopyq_laneq_u32(bmax, 3, bmax, 2);
    if (obmin) { *obmin = bmin; *obmax = bmax; }
    const V pass = vandq_u32(vcgtq_f32(FV_(nc->qmax), FV_(bmin)), vcgtq_f32(FV_(bmax), FV_(nc->qmin)));
    return vminvq_u32(pass) != 0;
}

/* The entries i0, i0+1, ... of the node: *out = the first index the lifted loop must run itself (STOP_CAND, STOP_BOUND), or n with STOP_EXIT when every
 * entry up to n - 1 is skipped (the loop's own exit follows: the caller hands over to the exit label). Returns 1 with *out and *stop set, or 0 with *why. */
static int ff_scan(const spu_context* ctx, uint32_t* out, int* stop, int* why, unsigned* npath)
{
    const u128* g = ctx->gpr;
    const uint32_t i0 = g[81]._u32[0], n = g[23]._u32[0];
    NodeCtx nc;
    if (!node_setup(ctx, &nc, why)) return 0;
    if (i0 >= n) { *out = i0; *stop = STOP_BOUND; return 1; }                                 /* not a state the loop is in: the lifted code decides */
    uint32_t i = i0, lim = i0 + SCAN_CAP;
    if (lim < i0 || lim > n) lim = n;
    int st = STOP_EXIT;
    for (; i < lim; i++) {
        const int r = entry_test(ctx->ls, &nc, i, 0, 0, npath);
        if (r) { st = r > 0 ? STOP_CAND : STOP_BOUND; break; }
    }
    if (st == STOP_EXIT && i != n) st = STOP_BOUND;                                           /* the per-call cap: stopped early, the lifted code goes on */
    *out = i; *stop = st;
    return 1;
}

/* r80 as the loop's iteration i leaves it: r36 + r35, r36 = r81 << 5 (r81 = i in every lane), r35 = the header quad rotated left one word */
static u128 entry_r80(const spu_context* ctx, uint32_t i)
{
    const V hdr = LQ(ctx->ls, ctx->gpr[1]._u32[0] + 0x50u);
    const uint32_t w[4] = { vgetq_lane_u32(hdr, 1), vgetq_lane_u32(hdr, 2), vgetq_lane_u32(hdr, 3), vgetq_lane_u32(hdr, 0) };
    u128 r;
    for (int k = 0; k < 4; k++) r._u32[k] = (i << 5) + w[k];
    return r;
}
/* the registers live at the exit label (liveness.py on the label, the same text in both modules): r0 r1 r80 r82..r127 */
static int live_at_exit(int r) { return r == 0 || r == 1 || r == 80 || r >= 82; }
/* the registers live at the hit path's first label (liveness.py, 0x10718 / 0x6F00): r0 r1 r23 r80 r81 r82..r127 */
static int live_at_cand(int r) { return r == 0 || r == 1 || r == 23 || r >= 80; }
static int s_jump_on = -1;                                 /* PS3_NATIVE_COL_JUMP: 0 = no hand-over to the exit / hit-path labels (the lifted code runs the entry itself) */

/* ---------------------------------------------------------------------------------- entry, check run, stats */
typedef struct {
    unsigned long long calls, adv, skipped, stop[STOP_N], decl[DECL_N], cmp, bad, path[3];
} Stat;
static _Thread_local Stat t_st[MOD_N];
static _Thread_local unsigned long long t_next_ns[MOD_N];
static int s_mode[MOD_N] = { -1, -1 };

/* Per-thread counters are added to these when a thread ends (and the process prints them at exit), so a short run (a host replay, a test) says
 * what the native did without a 10 s tick. Nothing shared is written on a call. */
static Stat g_tot[MOD_N];
static pthread_key_t s_key;
static pthread_once_t s_once = PTHREAD_ONCE_INIT;
static int s_key_ok;
static _Thread_local int t_reg;
static void thread_done(void* unused)
{
    (void)unused;
    for (int m = 0; m < MOD_N; m++) {
        const Stat* t = &t_st[m];
        __atomic_fetch_add(&g_tot[m].calls, t->calls, __ATOMIC_RELAXED); __atomic_fetch_add(&g_tot[m].adv, t->adv, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_tot[m].skipped, t->skipped, __ATOMIC_RELAXED); __atomic_fetch_add(&g_tot[m].cmp, t->cmp, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_tot[m].bad, t->bad, __ATOMIC_RELAXED);
        for (int k = 0; k < STOP_N; k++) __atomic_fetch_add(&g_tot[m].stop[k], t->stop[k], __ATOMIC_RELAXED);
        for (int k = 0; k < DECL_N; k++) __atomic_fetch_add(&g_tot[m].decl[k], t->decl[k], __ATOMIC_RELAXED);
        for (int k = 0; k < 3; k++) __atomic_fetch_add(&g_tot[m].path[k], t->path[k], __ATOMIC_RELAXED);
        memset((void*)t, 0, sizeof *t);
    }
}
static void key_make(void) { s_key_ok = pthread_key_create(&s_key, thread_done) == 0; }
static void thread_register(void)
{
    t_reg = 1;
    pthread_once(&s_once, key_make);
    if (s_key_ok) pthread_setspecific(s_key, &t_reg);
}
__attribute__((destructor)) static void cull_totals(void)
{
    thread_done(0);
    for (int m = 0; m < MOD_N; m++) {
        const Stat* s = &g_tot[m];
        if (!s->calls) continue;
        fprintf(stderr, "[%s] totals (threads that ended): calls %llu, advanced %llu, entries skipped %llu; stopped at: candidate %llu, loop exit %llu, outside the model %llu; "
                "declined: fpcr %llu, registers %llu, query %llu", k_mod[m].tag, s->calls, s->adv, s->skipped, s->stop[STOP_CAND], s->stop[STOP_EXIT], s->stop[STOP_BOUND],
                s->decl[DECL_FPCR], s->decl[DECL_REGS], s->decl[DECL_QUERY]);
        fprintf(stderr, "; entries decided: box as it is %llu, one matrix %llu, two matrices %llu", s->path[0], s->path[1], s->path[2]);
        if (s_mode[m] == 2) fprintf(stderr, ", compared %llu, differ %llu", s->cmp, s->bad);
        fputc('\n', stderr);
    }
}

static unsigned long long now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000000000ull + (unsigned long long)ts.tv_nsec;
}

static __attribute__((noinline, cold)) void stats(int m)
{
    const Stat* s = &t_st[m];
    fprintf(stderr, "[%s] (this SPU thread) cull ff %s@0x%X: calls %llu, advanced %llu, entries skipped %llu (%.1f per advance); stopped at: candidate %llu, "
            "loop exit %llu, outside the model %llu; declined: fpcr %llu, registers %llu, query %llu", k_mod[m].tag, k_mod[m].walk, k_mod[m].head,
            s->calls, s->adv, s->skipped, s->adv ? (double)s->skipped / (double)s->adv : 0.0, s->stop[STOP_CAND], s->stop[STOP_EXIT], s->stop[STOP_BOUND],
            s->decl[DECL_FPCR], s->decl[DECL_REGS], s->decl[DECL_QUERY]);
    fprintf(stderr, "; entries decided: box as it is %llu, one matrix %llu, two matrices %llu", s->path[0], s->path[1], s->path[2]);
    if (s_mode[m] == 2) fprintf(stderr, ", compared %llu, differ %llu", s->cmp, s->bad);
    fputc('\n', stderr);
}

/* mode 2: the model's verdict against the lifted loop's. The twin runs from the same registers to its first candidate (code 1, r81 = its index; the registers are
 * those of the hit path's first label) or to the loop's exit (code 2). A candidate at j: it must be the twin's first, and every register live at the hit path's
 * first label (liveness.py: r0 r1 r23 r80..) must be as the model leaves them (r81 = j, r80 = r80x). An exit: the twin must reach its exit and every register
 * live at the exit label (r0 r1 r80 r82..) must be as the model leaves them (r80 = r80x). A skip to an entry the model does not take: not beyond the first
 * candidate, and a second twin run up to j must leave every register live at the loop head as the model leaves them. Registers are saved and restored around
 * the twin runs (it has no stores). */
static __attribute__((noinline, cold)) void ff_check(spu_context* ctx, int m, uint32_t j, int stop, u128 r80x)
{
    Stat* s = &t_st[m];
    u128 saved[128];
    memcpy(saved, ctx->gpr, sizeof saved);
    const uint32_t i0 = saved[81]._u32[0], n = saved[23]._u32[0];
    if (i0 >= n) return;
    char msg[200]; msg[0] = 0;
    const int code = k_mod[m].twin(ctx, 0xFFFFFFFFu);                    /* the lifted loop to its first candidate or its exit */
    const uint32_t at = ctx->gpr[81]._u32[0];
    u128 after[128];
    memcpy(after, ctx->gpr, sizeof after);
    memcpy(ctx->gpr, saved, sizeof saved);
    if (stop == STOP_EXIT) {
        int reg = -1;
        if (code != 2) snprintf(msg, sizeof msg, "model hands over to the loop exit, the lifted loop stops at candidate %u (code %d, n %u)", at, code, n);
        else {
            for (int r = 0; r < 128 && reg < 0; r++) {
                if (!live_at_exit(r)) continue;
                const u128 w = r == 80 ? r80x : saved[r];
                if (memcmp(&after[r], &w, 16)) reg = r;
            }
            if (reg >= 0) snprintf(msg, sizeof msg, "at the loop exit the live register r%d differs", reg);
        }
    } else if (stop == STOP_CAND && code == 1 && j == at) {      /* hand-over to the hit path: every register live there is the twin's */
        int reg = -1;
        for (int r = 0; r < 128 && reg < 0; r++) {
            if (!live_at_cand(r)) continue;
            u128 w = saved[r];
            if (r == 80) w = r80x;
            if (r == 81) for (int k = 0; k < 4; k++) w._u32[k] = j;
            if (memcmp(&after[r], &w, 16)) reg = r;
        }
        if (reg >= 0) snprintf(msg, sizeof msg, "at the candidate %u the live register r%d differs", j, reg);
    } else if (stop == STOP_BOUND ? !(code == 1 ? j <= at : j < n) : (code != 1 || j != at)) {
        snprintf(msg, sizeof msg, "model stopped at %u (%s), the lifted loop at %u (code %d, n %u)", j, stop == STOP_BOUND ? "outside the model" : "candidate", at, code, n);
    } else if (j > i0) {
        const int c2 = k_mod[m].twin(ctx, j);
        int reg = -1;
        if (c2 != 3 || ctx->gpr[81]._u32[0] != j) reg = 81;
        for (int r = 0; r < 128 && reg < 0; r++) {
            if (!live_at_head(r)) continue;
            u128 w = saved[r];
            if (r == 81) for (int k = 0; k < 4; k++) w._u32[k] = j;
            if (memcmp(&ctx->gpr[r], &w, 16)) reg = r;
        }
        memcpy(ctx->gpr, saved, sizeof saved);
        if (reg >= 0) snprintf(msg, sizeof msg, "after skipping %u..%u: twin code %d, live register r%d differs", i0, j - 1, c2, reg);
    }
    s->cmp++;
    if (msg[0]) {
        const unsigned long long nb = ++s->bad;
        if (nb <= 12) fprintf(stderr, "[%s] check DIFFER #%llu: %s\n", k_mod[m].tag, nb, msg);
    }
}

static int cull_entry(spu_context* ctx, int m)
{
    if (__builtin_expect(__atomic_load_n(&s_mode[m], __ATOMIC_RELAXED) < 0, 0)) {
        const char* e = getenv(k_mod[m].env);
        const int v = e && e[0] ? (e[0] == '2' ? 2 : e[0] != '0') : 1;
        fprintf(stderr, "[%s] native collision-query cull fast-forward (image %d, loop head 0x%X of %s): %s\n", k_mod[m].tag, k_mod[m].image,
                k_mod[m].head, k_mod[m].walk, v == 2 ? "check run against the lifted loop" : v ? "on" : "off");
        __atomic_store_n(&s_mode[m], v, __ATOMIC_RELEASE);
    }
    if (!s_mode[m]) return 0;
    if (__builtin_expect(!t_reg, 0)) thread_register();
    Stat* s = &t_st[m];
    const unsigned long long nc = ++s->calls;
    if (!(nc & 0x3FF)) {
        const unsigned long long now = now_ns();
        if (!t_next_ns[m]) t_next_ns[m] = now + 10000000000ull;
        else if (now >= t_next_ns[m]) { t_next_ns[m] = now + 10000000000ull; stats(m); }
    }
#ifdef COL_NEON_SHIM       /* the host test: MXCSR round toward zero + flush to zero + denormals are zero, as the Switch's FPCR */
    if ((_mm_getcsr() & 0xE040u) != 0xE040u) { s->decl[DECL_FPCR]++; return 0; }
#endif
#if SPU_A64_FPCR
    /* the operations above assume the SPU run's FPCR (RZ + FZ): under any other the lifted code decides */
    if ((spu__fpcr_get() & SPU_FPCR_RZFZ) != SPU_FPCR_RZFZ) { s->decl[DECL_FPCR]++; return 0; }
#endif
    if (__builtin_expect(__atomic_load_n(&s_jump_on, __ATOMIC_RELAXED) < 0, 0)) {
        const char* e = getenv("PS3_NATIVE_COL_JUMP");
        __atomic_store_n(&s_jump_on, e && e[0] == '0' ? 0 : 1, __ATOMIC_RELEASE);
    }
    uint32_t j = 0; int stop = STOP_BOUND, why = 0;
    unsigned np[3] = { 0, 0, 0 };
    if (!ff_scan(ctx, &j, &stop, &why, np)) { s->decl[why]++; return 0; }
    s->path[0] += np[0]; s->path[1] += np[1]; s->path[2] += np[2];
    s->stop[stop]++;
    const uint32_t i0 = ctx->gpr[81]._u32[0], n = ctx->gpr[23]._u32[0];
    if (s_mode[m] == 2) {                                      /* the lifted loop is what stays */
        ff_check(ctx, m, j, stop, stop == STOP_EXIT ? entry_r80(ctx, n - 1u) : stop == STOP_CAND ? entry_r80(ctx, j) : ctx->gpr[80]);
        return 0;
    }
    if (s_jump_on && (stop == STOP_EXIT || stop == STOP_CAND)) {
        if (stop == STOP_EXIT) {                               /* the loop is done: r80 as its last iteration leaves it, and on to the exit label */
            ctx->gpr[80] = entry_r80(ctx, n - 1u);
            s->adv++; s->skipped += n - i0;
            return 2;
        }
        for (int k = 0; k < 4; k++) ctx->gpr[81]._u32[k] = j;  /* a candidate: r81 and r80 as the iteration leaves them, and on to the hit path */
        ctx->gpr[80] = entry_r80(ctx, j);
        if (j > i0) { s->adv++; s->skipped += j - i0; }
        return 3;
    }
    if (stop == STOP_EXIT) j = n - 1u;                         /* PS3_NATIVE_COL_JUMP=0: the last entry and the exit stay the lifted code's */
    if (j == i0) return 0;
    for (int k = 0; k < 4; k++) ctx->gpr[81]._u32[k] = j;
    s->adv++; s->skipped += j - i0;
    return 1;
}
static int cull_entry_213(spu_context* ctx) { return cull_entry(ctx, M213); }
static int cull_entry_220(spu_context* ctx) { return cull_entry(ctx, M220); }

__attribute__((constructor)) static void cull_register(void)
{
    spu_native_register(k_mod[M213].image, k_mod[M213].head, cull_entry_213);
    spu_native_register(k_mod[M220].image, k_mod[M220].head, cull_entry_220);
}
