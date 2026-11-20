/* test_cull.c -- job213_220_native.c (the collision-query cull fast-forward) against the lifted tree walks, through the engine's REAL dispatch code.
 *
 * What is the engine's: the function registry, spu_lookup, spu_lifted_lookup (how a job module's pc is resolved: the resident overlay the job's
 * GET marked), spu_native_register / spu_native_entry and its image matcher -- cut out of engine/runtime/spu/spu_channels.c by
 * extract_real_dispatch.py (see real_dispatch.h). What the test builds the way the job dispatch leaves a context: image_id = the policy
 * module's id, resident_ovl = 213 / 220, no resident code slot, a stale code_base. The lifted code is the real modules' tree walks (0x103B8 of
 * jobmod_8fd02a060da4_ef430, 0x6C64 of jobmod_cbb4b5c85d75_e59f8) with the hook and the twin patch_cull.py puts in, extracted by the script;
 * the reference is the same function WITHOUT the hook (renamed). The native is job213_220_native.c itself (x86: its NEON through the shim).
 * The walks' callees (the node pop, the push, the two hit handlers) and the game callback are the test's own deterministic stand-ins
 * (they log every call and what they were given: the logs of the two runs must be equal); everything else is the lifted code.
 *
 * Three kinds of case (cases <n> <seed> [mode]):
 *   unit   a random loop head (registers, local store: node header, entries, matrices, the query), run through spu_native_entry(ctx, head)
 *          -- the lifted code's own hook call -- against the lifted loop (the twin, and for the registers the twin run up to the native's index):
 *          the native must change r81 and nothing else (all 128 registers, the whole store), never move r81 past the lifted loop's first
 *          candidate or its last entry, stop exactly there when every float is in the model's range, and leave every register that is live at the
 *          head as the lifted loop would. A fifth of the cases carry special floats (zeros, denormals, 2^60 and 2^127, exponent 255 ...).
 *   walk   the whole tree walk from its entry through spu_lifted_lookup: random object, random nodes, hits of all three types, callbacks. The
 *          hooked run and the reference run must leave r0, r1, r3, r80..r127, the whole local store and pc equal, with equal call logs.
 *   negative controls: another overlay resident / none / other ids: the native must not run and the result must still match.
 * mode 0 = replay; 1 = also the native's own check run (PS3_NATIVE_J213/J220=2) on the unit cases; 2 = benchmark. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <signal.h>
#include <unistd.h>
#include <immintrin.h>

#include "spu_context.h"
#include "spu_helpers.h"
#include "real_dispatch.h"

extern void jobmod_8fd02a060da4_ef430_spu_func_000103B8(spu_context* ctx);          /* hooked: the lift as it is built */
extern void ref213_walk(spu_context* ctx);                                           /* the same function, no hook */
extern void jobmod_cbb4b5c85d75_e59f8_spu_func_00006BA0(spu_context* ctx);
extern void ref220_walk(spu_context* ctx);

#include "job213_220_native.c"      /* its constructor registers into the engine's table (rd: s_native) */

typedef void (*fn_t)(spu_context*);
static const struct { int image; uint32_t walk, head; const char* name; fn_t hooked, ref; } T[MOD_N] = {
    { 213, 0x103B8u, 0x105B8u, "213", jobmod_8fd02a060da4_ef430_spu_func_000103B8, ref213_walk },
    { 220, 0x6BA0u,  0x6DA0u,  "220", jobmod_cbb4b5c85d75_e59f8_spu_func_00006BA0, ref220_walk },   /* the walk is the chain 0x6BA0 (prologue) -> 0x6C44 -> 0x6C64 */
};

/* ---------------------------------------------------------------------------------- random */
static uint64_t rs = 0x2545F4914F6CDD1Dull;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 16); }
static uint32_t rn(uint32_t n) { return rnd() % n; }
static void put32(spu_context* c, uint32_t a, uint32_t v) { a &= SPU_LS_MASK; c->ls[a] = v >> 24; c->ls[a + 1] = v >> 16; c->ls[a + 2] = v >> 8; c->ls[a + 3] = v; }
static uint32_t get32(const spu_context* c, uint32_t a) { a &= SPU_LS_MASK; return ((uint32_t)c->ls[a] << 24) | (c->ls[a + 1] << 16) | (c->ls[a + 2] << 8) | c->ls[a + 3]; }
static void putq(spu_context* c, uint32_t a, uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3) { put32(c, a, w0); put32(c, a + 4, w1); put32(c, a + 8, w2); put32(c, a + 12, w3); }
static uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static float bitsf(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

/* a float for a coordinate: a plain value, or (spiky) one of the values the model has an edge at */
static uint32_t fl(int spiky)
{
    if (spiky && rn(100) < 12) {
        switch (rn(16)) {
        case 0: return 0u;
        case 1: return 0x80000000u;
        case 2: return rnd() & 0x807FFFFFu;                                  /* denormal, either sign */
        case 3: return 0x00800000u | (rnd() & 0x80000000u);                  /* 2^-126 */
        case 4: return 0x5D7FFFFFu | (rnd() & 0x80000000u);                  /* the largest below the model's 2^60 */
        case 5: return 0x5D800000u | (rnd() & 0x80000000u);                  /* 2^60 */
        case 6: return 0x5D800000u + rn(0x200000) + (rnd() & 0x80000000u);
        case 7: return 0x7E800000u + rn(0x800000);                           /* near 2^126..2^127 */
        case 8: return 0x7F800000u | (rnd() & 0x807FFFFFu);                  /* exponent 255 (an SPU number, the host's Inf/NaN) */
        case 9: return 0x7F7FFFFFu | (rnd() & 0x80000000u);                  /* FLT_MAX */
        case 10: return 0x3F800000u | (rnd() & 0x80000000u);
        case 11: return 0x5B000000u + rn(0x2000000);                         /* 2^54..2^62: where products reach FLT_MAX */
        case 12: return (rn(2) ? 0x3F000000u : 0x40000000u) | (rnd() & 0x80000000u);
        case 13: return 0x0000001u | (rnd() & 0x80000000u);                  /* the smallest denormal */
        case 14: return 0x7FFFFFFFu | (rnd() & 0x80000000u);                 /* a NaN pattern */
        default: return 0x00800000u + rn(0x100000);                          /* just above the flush limit */
        }
    }
    const int e = (int)rn(24) - 8;
    return ((uint32_t)(127 + e) << 23) | (rnd() & 0x7FFFFFu) | (rnd() & 0x80000000u);
}
/* a huge float: exponent 2^-27 .. 2^0 below the top (products of two reach exponent 255 and Inf - Inf happens) */
static uint32_t hugef(void) { return ((uint32_t)(100 + rn(28)) << 23) | (rnd() & 0x7FFFFFu) | (rnd() & 0x80000000u); }
static float frange(float lo, float hi) { return lo + (hi - lo) * (float)(rnd() & 0xFFFFFF) / 16777216.0f; }

/* a transform matrix (4 quadwords: the images of x, y, z and the translation, lane 3 free) at LS address a */
static void gen_matrix(spu_context* c, uint32_t a, int spiky)
{
    float m[4][4];
    const double ang = (double)frange(0, 6.2831853f), ca = __builtin_cos(ang), sa = __builtin_sin(ang);
    const float s = frange(0.4f, 2.5f);
    const int axis = (int)rn(3);
    for (int r = 0; r < 4; r++) for (int k = 0; k < 4; k++) m[r][k] = r == k && r < 3 ? 1.0f : 0.0f;
    const int u = (axis + 1) % 3, v = (axis + 2) % 3;
    m[u][u] = (float)ca * s; m[u][v] = (float)sa * s; m[v][u] = (float)-sa * s; m[v][v] = (float)ca * s; m[axis][axis] = s;
    m[3][0] = frange(-60, 60); m[3][1] = frange(-60, 60); m[3][2] = frange(-60, 60); m[3][3] = 1.0f;
    uint32_t w[4][4];
    for (int r = 0; r < 4; r++) for (int k = 0; k < 4; k++) w[r][k] = fbits(m[r][k]);
    if (spiky && rn(8) == 0) for (int r = 0; r < 4; r++) for (int k = 0; k < 4; k++) w[r][k] = fl(1);              /* wild */
    if (spiky) for (int r = 0; r < 4; r++) for (int k = 0; k < 4; k++) if (rn(100) < 6) w[r][k] = fl(1);
    if (spiky == 2) for (int r = 0; r < 4; r++) for (int k = 0; k < 4; k++) w[r][k] = hugef();                    /* overflow case */
    for (int r = 0; r < 4; r++) putq(c, a + 16 * r, w[r][0], w[r][1], w[r][2], w[r][3]);
}

/* The entries of a node, its matrices and header at the given addresses. An entry: the box (min / max, valid boxes), in lane 3 of its first quad the
 * type byte (12), the matrix index byte (13; negative = no matrix) and the child index. */
typedef struct { uint32_t n, base, idx2, mbase; } Node;
static void gen_node(spu_context* c, Node* nd, uint32_t n, uint32_t base, uint32_t idx2, uint32_t mbase, int spiky, int qcx, int qcy, int qcz)
{
    nd->n = n; nd->base = base; nd->idx2 = idx2; nd->mbase = mbase;
    uint32_t done[96]; int nd_done = 0;
    const int tf_pct = 30 + (int)rn(60);                                                  /* share of entries that carry a matrix */
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t e = base + 32u * i;
        const float cx = frange(-80, 80) + qcx, cy = frange(-80, 80) + qcy, cz = frange(-80, 80) + qcz;
        const float hx = frange(0.2f, 14), hy = frange(0.2f, 14), hz = frange(0.2f, 14);
        uint32_t lo[3] = { fbits(cx - hx), fbits(cy - hy), fbits(cz - hz) }, hi[3] = { fbits(cx + hx), fbits(cy + hy), fbits(cz + hz) };
        if (spiky) for (int k = 0; k < 3; k++) { if (rn(100) < 7) lo[k] = fl(1); if (rn(100) < 7) hi[k] = fl(1); }
        if (spiky == 2 && rn(4)) for (int k = 0; k < 3; k++) { lo[k] = hugef(); hi[k] = hugef(); }
        const uint32_t type = rn(10) < 5 ? 0 : 1 + rn(2), tf = rn(100) < (uint32_t)tf_pct;
        const uint32_t idx = tf ? rn(128) : 128 + rn(128);                                   /* matrix index byte: negative = the box as it is */
        putq(c, e, lo[0], lo[1], lo[2], (type << 24) | (idx << 16) | (rnd() & 0xFFFFu));
        putq(c, e + 16, hi[0], hi[1], hi[2], rnd());
        if (tf) {
            const int8_t sidx = (int8_t)idx;
            const uint32_t m1 = ((uint32_t)(int32_t)sidx << 6) + mbase, m2 = (((uint32_t)(int32_t)sidx + idx2) << 6) + mbase;
            for (int w = 0; w < 2; w++) {
                const uint32_t a = (w ? m2 : m1) & 0x3FFC0u;
                int seen = 0;
                for (int k = 0; k < nd_done; k++) seen |= done[k] == a;
                if (!seen && nd_done < 96) { done[nd_done++] = a; gen_matrix(c, a, spiky); }
            }
        }
    }
}

/* ---------------------------------------------------------------------------------- the unit cases: a loop head */
typedef struct { int tame, i0, n, two; } UCase;
static void gen_unit(spu_context* c, int m, UCase* uc)
{
    c->ls = c->ls_store;
    memset(c->ls, 0, SPU_LS_SIZE);
    memset(c->gpr, 0, sizeof c->gpr);
    for (int r = 0; r < 128; r++) for (int w = 0; w < 4; w++) c->gpr[r]._u32[w] = rnd() ^ (rnd() << 16);
    for (uint32_t i = 0; i < SPU_LS_SIZE; i += 64) { putq(c, i, rnd(), rnd(), rnd(), rnd()); }   /* sparse garbage: untouched memory is whatever it is */
    const int spiky = rn(5) == 0 ? (rn(5) == 0 ? 2 : 1) : 0;                       /* 2: also huge floats (overflow) */
    uc->tame = !spiky;
    const uint32_t sp = 0x3A000u + 16u * rn(0x200);
    const uint32_t n = 1 + rn(rn(4) ? 12 : 60), i0 = rn(8) ? rn(n < 5 ? n : 4) : rn(n);
    uc->n = (int)n; uc->i0 = (int)i0;
    const int mwrap = rn(30) == 0;                                                              /* the matrix table's address wraps now and then ... */
    uint32_t base = (mwrap || rn(30)) ? 0x04000u + 16u * rn(0x200) : 0xFFFFF000u + 16u * rn(0x80);     /* ... or the entries' (not both: they would overlap) */
    const uint32_t idx2 = rn(3) ? rn(5) : (uint32_t)(int32_t)((int)rn(9) - 4);
    const uint32_t mbase = !mwrap ? 0x20000u + 64u * rn(0x80) : 0xFFFFE000u + 64u * rn(0x80);
    const int qx = (int)rn(60) - 30, qy = (int)rn(60) - 30, qz = (int)rn(60) - 30;
    Node nd;
    gen_node(c, &nd, n, base, idx2, mbase, spiky, qx, qy, qz);
    putq(c, sp + 0x50, n, base, idx2, mbase);
    c->gpr[1]._u32[0] = sp;
    for (int k = 0; k < 4; k++) c->gpr[81]._u32[k] = i0;
    c->gpr[23]._u32[0] = n;
    for (int k = 0; k < 4; k++) c->gpr[82]._u32[k] = 0x00010203u;
    /* the query: r86 minimum, r84 maximum, r83 = rotqbyi(r86, 8) */
    const float qex = frange(1, 45), qey = frange(1, 45), qez = frange(1, 45);
    uint32_t qmin[3] = { fbits(qx - qex), fbits(qy - qey), fbits(qz - qez) }, qmax[3] = { fbits(qx + qex), fbits(qy + qey), fbits(qz + qez) };
    if (spiky) for (int k = 0; k < 3; k++) { if (rn(100) < 15) qmin[k] = fl(1); if (rn(100) < 15) qmax[k] = fl(1); }
    for (int k = 0; k < 3; k++) { c->gpr[86]._u32[k] = qmin[k]; c->gpr[84]._u32[k] = qmax[k]; }
    c->gpr[83]._u32[0] = c->gpr[86]._u32[2];
    if (rn(20) == 0) c->gpr[83]._u32[0] = fl(1);                                         /* r83 is not r86's word 2 (the test lane 3 reads it) */
    uc->two = rn(2);
    if (uc->two) { c->gpr[87]._u32[0] = rnd() | 1; c->gpr[88]._u32[0] = rnd() | 1; }
    else { c->gpr[87]._u32[0] = rnd() & 0xAAAAAAAAu; c->gpr[88]._u32[0] = rnd() & 0x55555555u; }
    if (rn(60) == 0) c->gpr[82]._u32[rn(4)] = rnd();                                     /* not the pattern: must decline */
    if (rn(60) == 0) c->gpr[81]._u32[1 + rn(3)] ^= 1u << rn(32);                         /* not a splat: must decline */
    c->pc = T[m].head; c->host_depth = 1;
    c->image_id = 2; c->resident_ovl = T[m].image; c->code_base = 0xDEAD0000u;
    memset(c->resident_code, 0, sizeof c->resident_code);
}


/* the lifted loop's first stop: *code 1 = a candidate at the returned index, 2 = the loop exits first (no candidate from here on) */
static uint32_t lifted_first_stop(spu_context* c, int m, int* code)
{
    u128 sv[128];
    memcpy(sv, c->gpr, sizeof sv);
    *code = k_mod[m].twin(c, 0xFFFFFFFFu);
    const uint32_t at = c->gpr[81]._u32[0];
    memcpy(c->gpr, sv, sizeof sv);
    return at;
}

static int rnd_pattern_ok(const spu_context* c)           /* r81 a splat and r82 the loop's shuffle pattern (else the native must decline) */
{
    for (int k = 1; k < 4; k++) if (c->gpr[81]._u32[k] != c->gpr[81]._u32[0]) return 0;
    for (int k = 0; k < 4; k++) if (c->gpr[82]._u32[k] != 0x00010203u) return 0;
    return 1;
}

static unsigned long long u_must_decl, u_cases, u_adv, u_decl, u_exact, u_early, u_bad, u_clean, u_clean_exact, u_chk, u_skipped, u_mismatch_ok;
static void vst1q_u32_dbg(uint32_t* p, V v) { _mm_storeu_si128((__m128i*)p, v); }

/* COL_DEBUG: per entry, the lifted loop's box (r7 / r8 after the entry, from the twin) against the model's, and the two verdicts */
static void dbg_entries(spu_context* b, int m, uint32_t from, uint32_t cnt)
{
    NodeCtx nc; int why = 0;
    if (!node_setup(b, &nc, &why)) { fprintf(stderr, "  debug: node_setup declined (%d)\n", why); return; }
    for (uint32_t e = from; e < from + cnt && e < b->gpr[23]._u32[0]; e++) {
        u128 sv[128]; memcpy(sv, b->gpr, sizeof sv);
        for (int k = 0; k < 4; k++) b->gpr[81]._u32[k] = e;
        const int code = k_mod[m].twin(b, e + 1);
        u128 r7 = b->gpr[7], r8 = b->gpr[8];
        memcpy(b->gpr, sv, sizeof sv);
        V bmin = K_(0), bmax = K_(0);
        const int v = entry_test(b->ls, &nc, e, &bmin, &bmax, 0);
        uint32_t mn[4], mx[4];
        vst1q_u32_dbg(mn, bmin); vst1q_u32_dbg(mx, bmax);
        fprintf(stderr, "  entry %u: lifted code %d (1 cand, 3 skipped), box min %08X %08X %08X max %08X %08X %08X | native verdict %d box min %08X %08X %08X max %08X %08X %08X\n", e, code,
                r7._u32[0], r7._u32[1], r7._u32[2], r8._u32[0], r8._u32[1], r8._u32[2], v, mn[0], mn[1], mn[2], mx[0], mx[1], mx[2]);
    }
}
static unsigned long long u_exits, u_exit_chk, u_cands, u_cand_chk;
static int run_unit(spu_context* a, spu_context* b, int m, unsigned long cs, int check_mode)
{
    UCase uc;
    gen_unit(a, m, &uc);
    memcpy(b, a, sizeof(spu_context));
    a->ls = a->ls_store; b->ls = b->ls_store;
    u128 orig[128];
    memcpy(orig, a->gpr, sizeof orig);
    const uint32_t i0 = orig[81]._u32[0], n = orig[23]._u32[0];
    const int pat_ok = rnd_pattern_ok(a);
    const int clean = uc.tame && pat_ok && (orig[83]._u32[0] == orig[86]._u32[2]);
    /* the inputs the native must decline: a pattern register that is not the loop's, a split r81, a query float with exponent 255 */
    int qbad = ((orig[83]._u32[0] & 0x7F800000u) == 0x7F800000u);
    for (int k = 0; k < 3; k++) qbad |= ((orig[86]._u32[k] & 0x7F800000u) == 0x7F800000u) | ((orig[84]._u32[k] & 0x7F800000u) == 0x7F800000u);
    const unsigned r0 = rd_native_ran();
    const int ret = spu_native_entry(a, T[m].head);              /* the lifted code's own call: the real matcher, then the native: 0 / 1 = r81 moved, 2 = go to the exit label */
    const int ran = (int)(rd_native_ran() - r0);
    char why[220]; why[0] = 0;
    /* the registers the native may write: r81 (a skip), r80 (the exit hand-over), r80 and r81 (the candidate hand-over) */
    for (int k = 0; k < 128 && !why[0]; k++) {
        const int ok = !check_mode && ((k == 81 && ret != 2) || (k == 80 && ret >= 2));
        if (!ok && memcmp(&a->gpr[k], &orig[k], 16)) snprintf(why, sizeof why, "register r%d changed (return %d: the native may write r81 / r80 only as documented)", k, ret);
    }
    if (!why[0] && memcmp(a->ls_store, b->ls_store, SPU_LS_SIZE)) snprintf(why, sizeof why, "the local store changed");
    if (!why[0] && (!pat_ok || qbad) && !check_mode && ret) snprintf(why, sizeof why, "the native ran on an input it must decline (pattern ok %d, query exponent 255 %d)", pat_ok, qbad);
    if (!why[0] && (!pat_ok || qbad)) u_must_decl++;
    const uint32_t j = a->gpr[81]._u32[0];
    for (int k = 1; k < 4 && !why[0]; k++) if (a->gpr[81]._u32[k] != (pat_ok || ret == 2 ? a->gpr[81]._u32[0] : orig[81]._u32[k])) snprintf(why, sizeof why, "r81 lanes differ");
    if (!why[0] && (ret != 0) != (ran != 0)) snprintf(why, sizeof why, "return %d but g_spu_native_ran moved by %d", ret, ran);
    if (!why[0] && check_mode && ret) snprintf(why, sizeof why, "check run returned %d", ret);
    if (!why[0] && !check_mode && ((ret == 1) != (j > i0 && ret != 3))) snprintf(why, sizeof why, "return %d with r81 %u -> %u", ret, i0, j);
    int code = 0;
    uint32_t at = 0;
    if (!why[0]) {
        at = lifted_first_stop(b, m, &code);
        if (!check_mode) {
            if (ret == 2) {
                if (code != 2) snprintf(why, sizeof why, "the native handed over to the loop exit but the lifted loop has a candidate at %u (n %u, from %u)", at, n, i0);
            } else if (ret == 3) {
                if (code != 1 || at != j) snprintf(why, sizeof why, "the native handed over to the hit path at %u but the lifted loop's first candidate is %u (code %d, n %u, from %u)", j, at, code, n, i0);
            } else {
                const uint32_t hi = code == 1 ? at : n - 1u;                 /* never past the first candidate; with none, short of the exit */
                if (j > hi) snprintf(why, sizeof why, "skipped past the lifted loop's first candidate: r81 %u, lifted stop %u (code %d, n %u)", j, at, code, n);
                else if (clean && code == 1 && (j != at || ret != 3)) snprintf(why, sizeof why, "an in-range case stopped early: r81 %u, lifted candidate %u (n %u, from %u)", j, at, n, i0);
                else if (clean && code == 2) snprintf(why, sizeof why, "an in-range case with no candidate did not reach the exit: r81 %u (n %u, from %u)", j, n, i0);
            }
        }
    }
    if (!why[0] && !check_mode && ret == 2) {                    /* the registers live at the exit label = the lifted loop run to its exit */
        u128 sv[128];
        memcpy(sv, b->gpr, sizeof sv);
        const int c2 = k_mod[m].twin(b, 0xFFFFFFFFu);
        int reg = -1;
        if (c2 != 2) reg = 81;
        for (int r = 0; r < 128 && reg < 0; r++) if (live_at_exit(r) && memcmp(&b->gpr[r], &a->gpr[r], 16)) reg = r;
        memcpy(b->gpr, sv, sizeof sv);
        if (reg >= 0) snprintf(why, sizeof why, "at the loop exit (twin code %d) the live register r%d differs", c2, reg);
        u_exit_chk++;
    }
    if (!why[0] && !check_mode && ret == 3) {                    /* the registers live at the hit path's first label = the lifted loop run to its first candidate */
        u128 sv[128];
        memcpy(sv, b->gpr, sizeof sv);
        const int c2 = k_mod[m].twin(b, 0xFFFFFFFFu);
        int reg = -1;
        if (c2 != 1) reg = 81;
        for (int r = 0; r < 128 && reg < 0; r++) if (live_at_cand(r) && memcmp(&b->gpr[r], &a->gpr[r], 16)) reg = r;
        memcpy(b->gpr, sv, sizeof sv);
        if (reg >= 0) snprintf(why, sizeof why, "at the candidate %u (twin code %d) the live register r%d differs", j, c2, reg);
        u_cand_chk++;
    }
    if (!why[0] && !check_mode && ret == 1) {                    /* the registers live at the head after the skip = the lifted loop run up to j */
        u128 sv[128];
        memcpy(sv, b->gpr, sizeof sv);
        const int c2 = k_mod[m].twin(b, j);
        int reg = -1;
        if (c2 != 3 || b->gpr[81]._u32[0] != j) reg = 81;
        for (int r = 0; r < 128 && reg < 0; r++) if (live_at_head(r) && memcmp(&b->gpr[r], &a->gpr[r], 16)) reg = r;
        memcpy(b->gpr, sv, sizeof sv);
        if (reg >= 0) snprintf(why, sizeof why, "after skipping %u..%u (twin code %d) the live register r%d differs", i0, j - 1, c2, reg);
        u_chk++;
    }
    u_cases++;
    if (ret) { u_adv++; u_skipped += ret == 2 ? n - i0 : j - i0; } else u_decl++;
    if (ret == 2) u_exits++;
    if (ret == 3) u_cands++;
    if (!why[0] && !check_mode) { if ((code == 1 && ret != 2 && j == at && ret == 3) || (code == 2 && ret == 2)) u_exact++; else u_early++; }
    if (clean) { u_clean++; if ((code == 1 && ret == 3 && j == at) || (code == 2 && ret == 2)) u_clean_exact++; }
    if (why[0]) { if (u_bad++ < 8) { fprintf(stderr, "unit case %lu (module %s, clean %d, n %u, i0 %u, two %d): %s\n", cs, T[m].name, clean, n, i0, uc.two, why); dbg_entries(b, m, i0, 4); } return 1; }
    return 0;
}

/* ---------------------------------------------------------------------------------- the walk cases */
#define MAXPOP 6u
#define MAXPUSH 3u
static struct {
    unsigned pops, pushes, nlog, calls;
    uint64_t digest, log[4096];
    Node nodes[4]; uint32_t flagw[4], rec[4];
} ss;
static void logv(uint64_t v) { ss.digest = (ss.digest ^ v) * 0x100000001B3ull; if (ss.nlog < 4096) ss.log[ss.nlog++] = v; }
/* the log takes the registers the callee READS (liveness: the lifted callees read r3 r4 (push) / r3 r4 r5 (the others); the callback gets four arguments r3..r6):
 * a register the callee does not take may hold anything the caller left in it */
static uint32_t stub_hash(spu_context* c, int id, int nargs)
{
    uint32_t h = 0x811C9DC5u ^ (uint32_t)id;
    for (int r = 3; r < 3 + nargs; r++) h = (h * 0x01000193u) ^ c->gpr[r]._u32[0];
    h = (h * 0x01000193u) ^ c->gpr[1]._u32[0];
    h = (h * 0x01000193u) ^ (ss.calls++);
    logv(((uint64_t)id << 32) | h);
    return h;
}
static void stub_scribble(spu_context* c, uint32_t h) { putq(c, 0x3FF00u + 16u * (h & 15u), h, h * 3, h * 5, h * 7); }
static void st_push(spu_context* c) { const uint32_t h = stub_hash(c, 1, 2); const uint32_t o = c->gpr[3]._u32[0] + 8236u;
    if (ss.pushes < MAXPUSH) { ss.pushes++; put32(c, o, get32(c, o) + 1); }
    c->gpr[3] = (u128){ ._u32 = { h, h, h, h } }; stub_scribble(c, h); }
static void st_pop(spu_context* c)
{
    const uint32_t h = stub_hash(c, 2, 3), o = c->gpr[3]._u32[0] + 8236u, frame = c->gpr[5]._u32[0];
    const Node* nd = &ss.nodes[ss.pops & 3];
    putq(c, frame, nd->n, nd->base, nd->idx2, nd->mbase);
    putq(c, frame + 16, h, ss.rec[ss.pops & 3], ss.flagw[ss.pops & 3], h >> 3);
    const uint32_t cnt = get32(c, o);
    if (cnt) put32(c, o, cnt - 1);
    if (++ss.pops >= MAXPOP) put32(c, o, 0);
    if (getenv("COL_TRACE") && ss.pops < 12) fprintf(stderr, "pop %u: obj %05X counter %u -> %u, frame %05X, node n=%u base=%05X\n", ss.pops, c->gpr[3]._u32[0], cnt, get32(c, o), frame, nd->n, nd->base);
    c->gpr[3] = (u128){ ._u32 = { h, h, h, h } };
}
static void st_hit2(spu_context* c) { const uint32_t h = stub_hash(c, 3, 3); c->gpr[3] = (u128){ ._u32 = { h, h, h, h } }; stub_scribble(c, h); }
static void st_hit4(spu_context* c) { const uint32_t h = stub_hash(c, 4, 3); c->gpr[3] = (u128){ ._u32 = { h, h, h, h } }; stub_scribble(c, h + 1); }
/* the game callback (the walks' only indirect call): returns a new hit budget (>= 0, not the current count) or -1 */
void spu_indirect_branch(spu_context* c)
{
    const uint32_t h = stub_hash(c, 5, 4);
    const uint32_t v = (h & 1) ? c->gpr[4]._u32[0] + 1 + ((h >> 8) & 3) : 0xFFFFFFFFu;
    c->gpr[3] = (u128){ ._u32 = { v, v, v, v } };
}
/* the walks' callees (the lifted ones are not linked): 213 0xFC80 push, 0xFE00 pop, 0xFA38 / 0x13608 hit handlers; 220 the same in the same order */
void jobmod_8fd02a060da4_ef430_spu_func_0000FC80(spu_context* c) { st_push(c); }
void jobmod_8fd02a060da4_ef430_spu_func_0000FE00(spu_context* c) { st_pop(c); }
void jobmod_8fd02a060da4_ef430_spu_func_0000FA38(spu_context* c) { st_hit2(c); }
void jobmod_8fd02a060da4_ef430_spu_func_00013608(spu_context* c) { st_hit4(c); }
void jobmod_cbb4b5c85d75_e59f8_spu_func_00006468(spu_context* c) { st_push(c); }
void jobmod_cbb4b5c85d75_e59f8_spu_func_000065E8(spu_context* c) { st_pop(c); }
void jobmod_cbb4b5c85d75_e59f8_spu_func_00006220(spu_context* c) { st_hit2(c); }
void jobmod_cbb4b5c85d75_e59f8_spu_func_00009BD0(spu_context* c) { st_hit4(c); }

static int g_walk_spiky;
static void gen_walk(spu_context* c, int m)
{
    c->ls = c->ls_store;
    memset(c->ls, 0, SPU_LS_SIZE);
    for (uint32_t i = 0; i < SPU_LS_SIZE; i += 16) if (!(i & 0x30)) putq(c, i, rnd(), rnd(), rnd(), rnd());
    memset(c->gpr, 0, sizeof c->gpr);
    for (int r = 0; r < 128; r++) for (int w = 0; w < 4; w++) c->gpr[r]._u32[w] = rnd() ^ (rnd() << 16);
    c->gpr[1]._u32[0] = 0x3E000u - 16u * rn(0x100);
    c->gpr[0]._u32[0] = 0x4000u + 4u * rn(0x2000);
    const uint32_t O = 0x14000u + 16u * rn(0x200);
    const int spiky = g_walk_spiky;
    memset(&ss, 0, sizeof ss);
    for (int k = 0; k < 4; k++) {
        gen_node(c, &ss.nodes[k], rn(10) ? 1 + rn(40) : rn(3), 0x04000u + 0x2000u * k + 16u * rn(8), rn(4), 0x20000u + 0x4000u * k + 64u * rn(16), spiky, 0, 0, 0);
        ss.flagw[k] = rn(2) ? rnd() | 1 : rnd() & 0xAAAAAAAAu;
        ss.rec[k] = rn(4) ? 0 : 0x38000u + 32u * k;
        if (ss.rec[k]) { putq(c, ss.rec[k], rnd(), rnd(), 0x00010000u + (1 + rn(3)), rnd()); }
    }
    put32(c, O + 8236u, 1 + rn(4));                                                      /* the pending node count */
    put32(c, O + 8256u, rn(20) ? rn(100) : 300 + rn(50));                                /* > 255: the walk leaves at once */
    /* the query boxes */
    const float qex = frange(2, 60), qey = frange(2, 60), qez = frange(2, 60);
    const uint32_t A = 0x30000u + 32u * rn(64), B = 0x32000u + 32u * rn(64);
    for (int w = 0; w < 2; w++) {
        const uint32_t a = w ? B : A;
        putq(c, a, fbits(-qex), fbits(-qey), fbits(-qez), rnd());
        putq(c, a + 16, fbits(qex), fbits(qey), fbits(qez), rnd());
    }
    c->gpr[3]._u32[0] = O; c->gpr[4]._u32[0] = A; c->gpr[5]._u32[0] = B;
    c->gpr[6]._u32[0] = rn(10) < 7 ? rnd() | 1 : 0;
    c->gpr[8]._u32[0] = rnd(); c->gpr[9]._u32[0] = rn(8); c->gpr[10]._u32[0] = 0x34000u + 16u * rn(64);
    c->pc = T[m].walk; c->host_depth = 1;
    c->image_id = 2; c->resident_ovl = T[m].image; c->code_base = 0xDEAD0000u;
    memset(c->resident_code, 0, sizeof c->resident_code);
}

static int same_walk(const spu_context* a, const spu_context* b, char* why, size_t wn)
{
    for (int r = 0; r < 128; r++)
        if ((r < 2 || r == 3 || r >= 80) && memcmp(&a->gpr[r], &b->gpr[r], 16)) { snprintf(why, wn, "register r%d differs", r); return 0; }
    for (uint32_t i = 0; i < SPU_LS_SIZE; i += 16)
        if (memcmp(a->ls_store + i, b->ls_store + i, 16)) { snprintf(why, wn, "local store differs at 0x%05X", i); return 0; }
    if (a->pc != b->pc) { snprintf(why, wn, "pc %x / %x", a->pc, b->pc); return 0; }
    return 1;
}

static unsigned long long w_cases, w_ran_cases, w_bad;
static volatile unsigned long g_cur; static volatile int g_cur_m, g_cur_var, g_cur_phase;
static spu_lifted_fn dispatch_fn(spu_context* c, int m)
{
    spu_lifted_fn f = c->resident_ovl == T[m].image ? spu_lifted_lookup(c, T[m].walk) : 0;
    if (!f) f = T[m].hooked;     /* a broken match: the lifted function is still what runs (its own branches do not read the ids), the native must not */
    return f;
}
static int run_walk(spu_context* a, spu_context* b, int m, unsigned long cs, int variant)
{
    static __typeof__(ss) ss0;
    static uint64_t logA[4096];
    gen_walk(a, m);
    ss0 = ss;
    if (variant == 1) a->resident_ovl = 216;                                              /* negative controls: the image match broken */
    if (variant == 2) { a->resident_ovl = 0; a->image_id = 2; }
    if (variant == 3) { a->resident_ovl = 218; a->image_id = 223; }
    memcpy(b, a, sizeof(spu_context));
    a->ls = a->ls_store; b->ls = b->ls_store;
    g_cur = cs; g_cur_m = m; g_cur_var = variant; g_cur_phase = 0; alarm(4);
    const unsigned r0 = rd_native_ran();
    ss = ss0;
    dispatch_fn(a, m)(a);
    g_cur_phase = 1;                                                                 /* the real path: lookup, the lifted walk, its hook -> spu_native_entry -> matcher -> native */
    const unsigned ran = rd_native_ran() - r0;
    const uint64_t dA = ss.digest; const unsigned nA = ss.nlog;
    memcpy(logA, ss.log, sizeof logA);
    ss = ss0;
    T[m].ref(b);                                                                          /* the reference: the lifted walk, no hook */
    alarm(0);
    char why[160]; why[0] = 0;
    int ok = same_walk(a, b, why, sizeof why);
    if (ok && (dA != ss.digest || nA != ss.nlog || memcmp(logA, ss.log, sizeof logA))) { ok = 0; snprintf(why, sizeof why, "the callee logs differ (%u / %u calls)", nA, ss.nlog); }
    if (variant) { if (ran) { ok = 0; snprintf(why, sizeof why, "the native ran (%u) with the image match broken (variant %d)", ran, variant); } }
    else { w_cases++; w_ran_cases += ran > 0; }
    if (!ok && w_bad++ < 8) fprintf(stderr, "walk case %lu (module %s, variant %d): %s\n", cs, T[m].name, variant, why);
    return !ok;
}

/* ---------------------------------------------------------------------------------- the benchmark */
static double nsnow(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e9 + t.tv_nsec; }
static void bench(unsigned long reps)
{
    spu_context* a = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    spu_context* b = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    memset(a, 0, sizeof *a); memset(b, 0, sizeof *b);
    for (int m = 0; m < MOD_N; m++) {
        for (int two = 0; two < 2; two++) for (int flagneg = 0; flagneg < 2; flagneg++) {
            /* a node of 48 entries none of which overlaps the query: the loop goes to its end (the common case) */
            const uint32_t n = 48;
            gen_unit(a, m, &(UCase){0});
            const uint32_t sp = a->gpr[1]._u32[0], base = 0x05000u, mbase = 0x20000u;
            putq(a, sp + 0x50, n, base, 1, mbase);
            for (int k = 0; k < 4; k++) { a->gpr[81]._u32[k] = 0; a->gpr[82]._u32[k] = 0x00010203u; }
            a->gpr[23]._u32[0] = n;
            for (int k = 0; k < 3; k++) { a->gpr[86]._u32[k] = fbits(-1.0f); a->gpr[84]._u32[k] = fbits(1.0f); }
            a->gpr[83]._u32[0] = a->gpr[86]._u32[2];
            if (two) { a->gpr[87]._u32[0] = a->gpr[88]._u32[0] = 1; } else { a->gpr[87]._u32[0] = 2; a->gpr[88]._u32[0] = 1; }
            for (uint32_t i = 0; i < n; i++) {
                const uint32_t e = base + 32 * i;
                putq(a, e, fbits(500.f + i), fbits(500.f), fbits(500.f), (uint32_t)(flagneg ? 0x80u + (i & 7) : (i & 7)) << 16);
                putq(a, e + 16, fbits(510.f + i), fbits(510.f), fbits(510.f), 0);
            }
            for (int k = -4; k < 12; k++) { const uint32_t ma = ((uint32_t)k << 6) + mbase; putq(a, ma, fbits(1.0f), 0, 0, 0); putq(a, ma + 16, 0, fbits(1.0f), 0, 0); putq(a, ma + 32, 0, 0, fbits(1.0f), 0); putq(a, ma + 48, 0, 0, 0, fbits(1.0f)); }   /* identity: the boxes stay where they are */
            memcpy(b, a, sizeof(spu_context)); a->ls = a->ls_store; b->ls = b->ls_store;
            u128 g0[128]; memcpy(g0, a->gpr, sizeof g0);
            double t0 = nsnow();
            for (unsigned long r = 0; r < reps; r++) { memcpy(b->gpr, g0, sizeof g0); k_mod[m].twin(b, 0xFFFFFFFFu); }
            double tl = (nsnow() - t0) / reps;
            t0 = nsnow();
            for (unsigned long r = 0; r < reps; r++) { memcpy(a->gpr, g0, sizeof g0); spu_native_entry(a, T[m].head); }
            double tn = (nsnow() - t0) / reps;
            printf("module %s, 48 entries skipped, %s, %s: lifted loop %.0f ns (%.1f ns/entry), native %.0f ns (%.1f ns/entry), %.1fx  [r81 -> %u]\n",
                   T[m].name, flagneg ? "flag byte < 0 (box as it is)" : "matrix", two ? "second matrix" : "one matrix", tl, tl / n, tn, tn / n, tl / tn, a->gpr[81]._u32[0]);
        }
    }
    /* whole walks, realistic: tame data, hits of every type */
    const unsigned long W = 400;
    for (int m = 0; m < MOD_N; m++) {
        double tl = 0, tn = 0;
        for (unsigned long w = 0; w < W; w++) {
            g_walk_spiky = 0;
            static __typeof__(ss) ss0;
            gen_walk(a, m); ss0 = ss;
            memcpy(b, a, sizeof(spu_context)); a->ls = a->ls_store; b->ls = b->ls_store;
            ss = ss0; double t0 = nsnow(); T[m].hooked(a); tn += nsnow() - t0;
            ss = ss0; t0 = nsnow(); T[m].ref(b); tl += nsnow() - t0;
        }
        printf("module %s, whole walks (%lu random tame walks): lifted %.0f ns, with the native %.0f ns, %.2fx\n", T[m].name, W, tl / W, tn / W, tl / tn);
    }
}

static void on_alarm(int s) { (void)s; fprintf(stderr, "HANG: walk case %lu (module %d, variant %d, phase %d: %s) did not finish in 4 s; stub calls %u pops %u pushes %u\n", g_cur, g_cur_m, g_cur_var, g_cur_phase, g_cur_phase ? "reference" : "hooked", ss.calls, ss.pops, ss.pushes); _exit(9); }

int main(int argc, char** argv)
{
    const unsigned long cases = argc > 1 ? strtoul(argv[1], 0, 0) : 20000;
    rs ^= (argc > 2 ? strtoull(argv[2], 0, 0) : 1) * 0x9E3779B97F4A7C15ull;
    const int mode = argc > 3 ? atoi(argv[3]) : 0;
    _mm_setcsr(0xE040u | 0x1F80u);                                            /* round toward zero + flush to zero + denormals are zero */
    setenv("PS3_NATIVE_J213", mode == 1 ? "2" : "1", 1);
    setenv("PS3_NATIVE_J220", mode == 1 ? "2" : "1", 1);
    setvbuf(stdout, 0, _IONBF, 0);
    signal(SIGALRM, on_alarm);
    alarm(3000);
    /* the job modules as jobmods_register.c registers them: spu_begin_image(N); <module>_spu_recomp_register(); (by signature, no region) */
    for (int m = 0; m < MOD_N; m++) { spu_begin_image(T[m].image); spu_register_function(T[m].walk, T[m].hooked); }
    spu_begin_image(0);
    if (s_native_n != 2 || s_native[0].image_id != 213 || s_native[0].addr != 0x105B8u || s_native[1].image_id != 220 || s_native[1].addr != 0x6DA0u) {
        fprintf(stderr, "REGISTRATION: the constructor left %d table entries (want 213@0x105B8 and 220@0x6DA0)\n", s_native_n);
        return 2;
    }
    rd_native_enable(1);
    if (mode == 2) { bench(argc > 1 ? cases : 20000); return 0; }
    spu_context* a = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    spu_context* b = (spu_context*)aligned_alloc(64, (sizeof(spu_context) + 63) & ~63ull);
    memset(a, 0, sizeof *a); memset(b, 0, sizeof *b);
    unsigned long bad = 0;
    for (int m = 0; m < MOD_N; m++)
        for (unsigned long c = 0; c < cases; c++) { if (getenv("COL_VERBOSE")) fprintf(stderr, "unit %d/%lu\n", m, c); bad += run_unit(a, b, m, c, mode == 1); }
    printf("unit cases %llu through spu_native_entry: native advanced %llu (%llu entries skipped; %llu of them handed over to the loop exit, register check at the exit %llu; %llu handovers to the hit path, register check %llu), declined/no-op %llu; stopped exactly where the lifted loop would (its first candidate, or its exit) in %llu, earlier in %llu; "
           "in-range cases %llu of which exact %llu; register checks at the new head %llu; cases the native must decline (pattern / split r81 / query exponent 255) %llu; FAILED %llu\n",
           u_cases, u_adv, u_skipped, u_exits, u_exit_chk, u_cands, u_cand_chk, u_decl, u_exact, u_early, u_clean, u_clean_exact, u_chk, u_must_decl, u_bad);
    if (mode == 1) {
        for (int m = 0; m < MOD_N; m++) {
            printf("check run, module %s: compared %llu, differ %llu\n", T[m].name, t_st[m].cmp, t_st[m].bad);
            if (!t_st[m].cmp || t_st[m].bad) bad++;
        }
        return bad != 0;
    }
    const unsigned long wc = cases / 6 + 1;
    for (int m = 0; m < MOD_N; m++)
        for (unsigned long c = 0; c < wc; c++) { g_walk_spiky = rn(5) == 0; bad += run_walk(a, b, m, c, 0); }
    printf("walk cases %llu through spu_lifted_lookup + the lifted walk + the hook: native ran in %llu, FAILED %llu\n", w_cases, w_ran_cases, w_bad);
    unsigned long ncb = 0;
    unsigned long long nbad = 0;
    const unsigned long before = w_bad;
    for (int variant = 1; variant <= 3; variant++)
        for (int m = 0; m < MOD_N; m++)
            for (unsigned long c = 0; c < 150; c++) { g_walk_spiky = 0; nbad += run_walk(a, b, m, c, variant); ncb++; }
    printf("negative controls (match broken: other overlay / none / other ids): %lu runs, failed %llu (native ran or result differs), misses counted %u / %u\n", ncb, nbad,
           rd_native_misses(0x105B8u), rd_native_misses(0x6DA0u));
    (void)before;
    for (int m = 0; m < MOD_N; m++) stats(m);
    if (!u_adv || !w_ran_cases || w_ran_cases * 4 < w_cases) { fprintf(stderr, "COVERAGE: the native advanced %llu unit cases and ran in %llu of %llu walks\n", u_adv, w_ran_cases, w_cases); bad++; }
    return bad != 0 || nbad != 0 || u_bad || w_bad;
}
