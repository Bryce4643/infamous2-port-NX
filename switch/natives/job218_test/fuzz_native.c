/* fuzz_native.c -- HOST TEST ONLY: differential fuzz of the job 218 natives against the lifted functions, on the real dispatch path.
 *
 * This translation unit IS job218_native.c (it includes it) plus a hook that every native entry calls first. With
 * PS3_J218_FUZZ=<rounds> each call that reaches a native first runs <rounds> fuzz rounds on the call's own context:
 *   save the local store, the registers and the pc; mutate them (garbage in the unused lanes, random counts and pointers inside
 *   the store, random bytes where the inputs are, forced slot collisions, stores aimed at the inputs, overlapping copies ...);
 *   run the native model on a copy; run the lifted function on the real context; compare the whole local store and every register
 *   the ABI lets a caller see (r0, r1, r80..r127) plus the registers the model sets itself (k_fn[].xr); restore everything.
 * A model that declines a mutated call is counted (the lifted code then simply runs: nothing to compare).
 * PS3_J218_FUZZ_SEED=<n> seeds the generator. Output: "[j218-fuzz] ..." lines at exit and on the first 20 differences. */
#define J218_TEST_HOOK(ctx, fn) j218_fuzz_hook((ctx), (fn))
static void j218_fuzz_hook(void* ctx, int fn);
#include "job218_native.c"

static unsigned long long s_fz_cases[FN_N], s_fz_declined[FN_N], s_fz_bad[FN_N], s_fz_native[FN_N];
static _Thread_local uint64_t t_rng;
static uint64_t rnd(void)
{
    uint64_t x = t_rng;
    if (!x) { const char* e = getenv("PS3_J218_FUZZ_SEED"); x = 0x9E3779B97F4A7C15ull ^ (uint64_t)(e ? strtoull(e, 0, 0) : 1) ^ (uint64_t)(uintptr_t)&x; }
    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
    return t_rng = x;
}
static uint32_t rn(uint32_t n) { return n ? (uint32_t)(rnd() >> 11) % n : 0; }
static void put32(uint8_t* ls, uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(ls + (a & SPU_LS_MASK & ~3u), &v, 4); }
static uint32_t get32(const uint8_t* ls, uint32_t a) { uint32_t v; memcpy(&v, ls + (a & SPU_LS_MASK & ~3u), 4); return __builtin_bswap32(v); }

static void fz_garbage_lanes(u128* g)                      /* lanes 1..3 of the argument registers: the model reads word 0 only */
{
    for (int r = 3; r <= 22; r++) for (int k = 1; k < 4; k++) g[r]._u32[k] = (uint32_t)rnd();
}

static void fz_mutate(spu_context* ctx, int fn)
{
    uint8_t* ls = ctx->ls;
    u128* g = ctx->gpr;
    const unsigned mode = rn(8);
    if (mode < 6) fz_garbage_lanes(g);
    /* flip bytes next to the pointers the arguments hold */
    const unsigned flips = rn(4);
    for (unsigned f = 0; f < flips; f++) {
        const uint32_t p = g[3 + rn(9)]._u32[0];
        if (p < 0x40000u) ls[(p + rn(600) - (rn(2) ? 0 : 64)) & SPU_LS_MASK] ^= (uint8_t)(1u << rn(8));
    }
    if (fn == FN_COPY) {
        const unsigned kind = rn(10);
        const uint32_t n = kind < 7 ? rn(40) : kind < 9 ? rn(200) : rn(1200);
        uint32_t d = (rn(0x3800) << 4), s = (rn(0x3800) << 4);
        if (rn(3) == 0) s = d + (rn(40) << 4) - (rn(40) << 4);                       /* overlapping ranges */
        if (rn(5) == 0) d = s;                                                          /* the same range */
        if (rn(4) == 0) { d += rn(16); s += rn(16); }                                   /* unaligned */
        if (rn(20) == 0) s = 0x3FF00 - (rn(8) << 4);                                    /* near the end of the store */
        g[3]._u32[0] = d & 0x3FFFFu; g[4]._u32[0] = s & 0x3FFFFu; g[5]._u32[0] = n;
        for (uint32_t i = 0; i < n * 16 && i < 4096; i++) ls[(g[4]._u32[0] + i) & SPU_LS_MASK] = (uint8_t)rnd();
        if (rn(6) == 0) { g[5]._u32[0] = rn(2) ? 0x10000u + rn(100) : 0xFFFFFFF8u + rn(8); }
    } else if (fn == FN_Q15) {
        const uint32_t dst = g[3]._u32[0], data = g[4]._u32[0], list = g[6]._u32[0], tab = g[7]._u32[0];
        uint32_t n = g[5]._u32[0];
        if (rn(3) == 0) { n = 1 + rn(40); g[5]._u32[0] = n; }
        const uint32_t K = (n + 7) >> 3;
        if (rn(2) && data < 0x3E000u) for (uint32_t i = 0; i < 48 * (K + 1); i++) ls[(data + i) & SPU_LS_MASK] = (uint8_t)rnd();   /* any bits */
        if (rn(2)) for (uint32_t i = 0; i < 16 * (K + 1); i += 2) {                                                              /* slots */
            uint32_t sl = rn(6) == 0 ? 0 : rn(300);
            if (rn(10) == 0 && data >= dst) sl = (data - dst) / 48 + rn(3);                                                       /* a store into the data */
            if (rn(12) == 0 && list >= dst) sl = (list - dst) / 48 + rn(2);                                                       /* ... into the list */
            if (rn(12) == 0) sl = (0x1E3A0u - dst) / 48;                                                                           /* ... into the pool */
            ls[(list + i) & SPU_LS_MASK] = (uint8_t)(sl >> 8); ls[(list + i + 1) & SPU_LS_MASK] = (uint8_t)sl;
        }
        if (rn(3) == 0) for (uint32_t i = 0; i < 8 * K; i++) {                                                                    /* duplicate slots */
            const uint32_t a = get32(ls, list + 4 * (i >> 1)) >> 16;
            ls[(list + 2 * i) & SPU_LS_MASK] = (uint8_t)(a >> 8); ls[(list + 2 * i + 1) & SPU_LS_MASK] = (uint8_t)a;
        }
        if (rn(25) == 0) ls[(tab + rn(64)) & SPU_LS_MASK] ^= 0x01;                                                                 /* a pattern changed: decline */
        if (rn(30) == 0) g[3]._u32[0] = dst + 1 + rn(15);                                                                          /* unaligned */
        if (rn(40) == 0) g[5]._u32[0] = rn(2) ? 0u : 0x10001u;
    } else if (fn == FN_HIER) {
        /* a list with chosen dependencies: PS3_J218_HDEP = 0 any, 1 only the same group (4 words), 2 the group before, 3 two groups before,
         * 4 three or more before, 5 none (every parent is a joint no word of the list names) */
        uint32_t P = g[3]._u32[0];
        const uint32_t list = g[6]._u32[0];
        if (rn(10) == 0) { P = ((rn(2) ? list : 0x1E150u + 16 * rn(12)) - 48 * rn(20)) & 0x3FFF0u; g[3]._u32[0] = P; }   /* the world array just below the list or the constants */
        static int dep = -1;
        if (dep < 0) { const char* e = getenv("PS3_J218_HDEP"); dep = e ? atoi(e) : 0; }
        uint32_t n = 1 + rn(40);
        if (rn(4) == 0) n = g[7]._u32[0] > 0 && g[7]._u32[0] < 200 ? g[7]._u32[0] : n;
        g[7]._u32[0] = n;
        const uint32_t ne = ((n + 3) >> 2) * 4;
        uint32_t dst[256];
        const uint32_t nd = 4 + rn(20);                                              /* joints named: 0..nd-1 + 1 */
        for (uint32_t e = 0; e < ne; e++) {
            uint32_t d = rn(nd);
            if (dep == 5) d = rn(nd);
            uint32_t p;
            const unsigned kind = dep ? dep : 1 + rn(4);
            const uint32_t grp = e >> 2;
            uint32_t lo_e = 0, hi_e = 0;                                              /* the range of earlier words a parent may come from */
            if (kind == 1) { lo_e = grp * 4; hi_e = e; }
            else if (kind == 2 && grp >= 1) { lo_e = (grp - 1) * 4; hi_e = grp * 4; }
            else if (kind == 3 && grp >= 2) { lo_e = (grp - 2) * 4; hi_e = (grp - 1) * 4; }
            else if (kind == 4 && grp >= 3) { lo_e = 0; hi_e = (grp - 2) * 4; }
            if (kind != 5 && hi_e > lo_e) p = dst[lo_e + rn(hi_e - lo_e)];
            else p = nd + 1 + rn(8);                                                  /* a joint no word names */
            if (rn(12) == 0) p = 0x4000 + rn(0x3000);                                 /* no parent */
            if (rn(3) == 0) p |= 0x8000;                                              /* the inverse flag */
            dst[e] = d;
            put32(ls, list + 4 * e, (d << 16) | p);
        }
        if (rn(8) == 0) {                                                                /* one word whose joint is stored over the list, or the constants */
            const uint32_t e = rn(ne), lo_a = rn(2) ? (list & 0x3FFF0u) + 16 * rn((ne >> 2) + 1) : 0x1E150u + 16 * rn(12);
            for (uint32_t d = 0; d < 0x10000u; d++)
                if (((P + 48u * d) & 0x3FFF0u) <= lo_a && lo_a < ((P + 48u * d) & 0x3FFF0u) + 48) {
                    const uint32_t w = get32(ls, list + 4 * e); put32(ls, list + 4 * e, (d << 16) | (w & 0xFFFFu)); break;
                }
        }
        if (rn(6) == 0) g[4]._u32[0] = (P + 16 * rn(4)) & 0x3FFF0u;                   /* the local array on the world array: reads of what the pass stores */
        if (rn(8) == 0) g[5]._u32[0] = (P + 48 * rn(nd)) & 0x3FFF0u;                  /* the record of 'no parent' inside the world array */
    } else {
        /* the other models: flip bits in the float data next to every pointer register (exponents too) */
        for (unsigned f = 0; f < 3; f++) {
            const uint32_t p = g[3 + rn(9)]._u32[0];
            if (p < 0x3F000u) put32(ls, p + 4 * rn(40), (uint32_t)rnd() & (rn(2) ? 0xFFFFFFFFu : 0xFF800000u));
        }
    }
}

static int fz_cmp(spu_context* ctx, const uint8_t* cp, const u128* gn, const u128* g0, int fn, uint32_t* first)
{
    if (memcmp(ctx->ls, cp, SPU_LS_SIZE)) {
        for (uint32_t i = 0; i < SPU_LS_SIZE; i++) if (ctx->ls[i] != cp[i]) { *first = i; return 1; }
    }
    for (int r = 0; r < 128; r++)
        if ((r < 2 || r >= 80) && memcmp(&ctx->gpr[r], &g0[r], 16)) { *first = 0x100000u + (uint32_t)r; return 2; }
    for (int k = 0; k < 4; k++) {
        const int r = k_fn[fn].xr[k];
        if (r && memcmp(&ctx->gpr[r], &gn[r], 16)) { *first = 0x100000u + (uint32_t)r; return 3; }
    }
    return 0;
}

#include <x86intrin.h>
static unsigned long long s_bn_calls[FN_N], s_bn_lift[FN_N], s_bn_nat[FN_N];
/* PS3_J218_BENCH=<reps>: time the lifted function and the model on the real calls (x86 cycles; the model alone, without the hook) */
static void j218_bench(spu_context* ctx, int fn, int reps)
{
    void (*lifted)(spu_context*) = spu_lookup(k_fn[fn].addr, ctx->resident_ovl);
    if (!lifted) return;
    static _Thread_local uint8_t* cp;
    if (!cp) cp = (uint8_t*)malloc(SPU_LS_SIZE);
    memcpy(cp, ctx->ls, SPU_LS_SIZE);
    u128 g0[128], gn[128];
    memcpy(g0, ctx->gpr, sizeof g0);
    int why = DECL_NONE;
    memcpy(gn, g0, sizeof gn);
    if (!j218_core(fn, gn, cp, &why)) return;               /* declined: nothing to compare */
    const int32_t si = (int32_t)ctx->image_id;
    const uint32_t r0 = ctx->gpr[0]._u32[0], pc0 = ctx->pc;
    unsigned long long t0 = __rdtsc();
    for (int r = 0; r < reps; r++) {
        memcpy(ctx->gpr, g0, sizeof g0);
        t_bypass = 1; ctx->host_depth++; lifted(ctx); spu_drain_call(ctx, r0); ctx->host_depth--; spu_img_restore(ctx, si); t_bypass = 0;
    }
    unsigned long long t1 = __rdtsc();
    for (int r = 0; r < reps; r++) { memcpy(gn, g0, sizeof gn); j218_core(fn, gn, cp, &why); }
    unsigned long long t2 = __rdtsc();
    memcpy(ctx->gpr, g0, sizeof g0);
    ctx->pc = pc0;
    s_bn_calls[fn] += (unsigned)reps; s_bn_lift[fn] += t1 - t0; s_bn_nat[fn] += t2 - t1;
}

static void j218_fuzz_hook(void* vctx, int fn)
{
    spu_context* ctx = (spu_context*)vctx;
    { static int reps = -1;
      if (reps < 0) { const char* e = getenv("PS3_J218_BENCH"); reps = e ? atoi(e) : 0; }
      if (reps > 0 && fn != FN_LOOP) { j218_bench(ctx, fn, reps); return; } }
    static int rounds = -1;
    if (rounds < 0) { const char* e = getenv("PS3_J218_FUZZ"); rounds = e ? atoi(e) : 0; }
    if (rounds <= 0 || fn == FN_LOOP) return;
    static _Thread_local uint8_t *bk, *cp;
    if (!bk) { bk = (uint8_t*)malloc(SPU_LS_SIZE); cp = (uint8_t*)malloc(SPU_LS_SIZE); }
    void (*lifted)(spu_context*) = spu_lookup(k_fn[fn].addr, ctx->resident_ovl);
    if (!lifted) return;
    u128 gbk[128];
    memcpy(bk, ctx->ls, SPU_LS_SIZE);
    memcpy(gbk, ctx->gpr, sizeof gbk);
    const uint32_t pc0 = ctx->pc;
    for (int rd = 0; rd < rounds; rd++) {
        fz_mutate(ctx, fn);
        memcpy(cp, ctx->ls, SPU_LS_SIZE);
        u128 g0[128], gn[128];
        memcpy(g0, ctx->gpr, sizeof g0);
        memcpy(gn, ctx->gpr, sizeof gn);
        int why = DECL_NONE;
        __atomic_fetch_add(&s_fz_cases[fn], 1, __ATOMIC_RELAXED);
        if (!j218_core(fn, gn, cp, &why)) {
            __atomic_fetch_add(&s_fz_declined[fn], 1, __ATOMIC_RELAXED);
        } else {
            __atomic_fetch_add(&s_fz_native[fn], 1, __ATOMIC_RELAXED);
            const int32_t si = (int32_t)ctx->image_id;
            const uint32_t r0 = ctx->gpr[0]._u32[0];
            t_bypass = 1;
            ctx->host_depth++; lifted(ctx); spu_drain_call(ctx, r0); ctx->host_depth--;
            spu_img_restore(ctx, si);
            t_bypass = 0;
            uint32_t first = 0;
            const int d = fz_cmp(ctx, cp, gn, g0, fn, &first);
            if (d) {
                const unsigned long long nb = __atomic_add_fetch(&s_fz_bad[fn], 1, __ATOMIC_RELAXED);
                if (nb <= 20)
                    fprintf(stderr, "[j218-fuzz] DIFFER %s #%llu: %s at 0x%X; r3..r7 = %X %X %X %X %X\n", k_fn[fn].name, nb,
                            d == 1 ? "local store" : "register", first, g0[3]._u32[0], g0[4]._u32[0], g0[5]._u32[0], g0[6]._u32[0], g0[7]._u32[0]);
            }
        }
        memcpy(ctx->ls, bk, SPU_LS_SIZE);
        memcpy(ctx->gpr, gbk, sizeof gbk);
        ctx->pc = pc0;
    }
}

__attribute__((destructor)) static void j218_fuzz_report(void)
{
    for (int f = 0; f < FN_N; f++)
        if (s_bn_calls[f])
            fprintf(stderr, "[j218-bench] %s 0x%X: %llu calls: lifted %.0f cycles/call, model %.0f cycles/call, x%.2f\n", k_fn[f].name, k_fn[f].addr,
                    s_bn_calls[f], (double)s_bn_lift[f] / s_bn_calls[f], (double)s_bn_nat[f] / s_bn_calls[f], (double)s_bn_lift[f] / (double)(s_bn_nat[f] ? s_bn_nat[f] : 1));
    for (int f = 0; f < FN_N; f++)
        if (s_fz_cases[f])
            fprintf(stderr, "[j218-fuzz] %s 0x%X: %llu cases, model took %llu, declined %llu, DIFFER %llu\n", k_fn[f].name, k_fn[f].addr,
                    s_fz_cases[f], s_fz_native[f], s_fz_declined[f], s_fz_bad[f]);
}
