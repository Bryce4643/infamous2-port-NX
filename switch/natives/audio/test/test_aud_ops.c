/* test_aud_ops.c -- aud_ops.h / aud_float.h (the one-word operations of the generated scalar blocks) against the engine's own functions, on this host.
 *
 *   csflt, cflts, cfltu, frest: all 2^32 inputs (every scale the audio blocks use), each compared with the engine's four-lane function
 *   (spu_csflt, spu_cflts, spu_cfltu, spu_frest) on a splatted word; fi: all 2^19 values of the interpolation operand against random estimates
 *   and the estimates frest produces, plus random pairs; fa, fs, fm, fma, fms, fnms: random operands (every class: normal, denormal, zero of both signs,
 *   exponent 255 / Inf / NaN patterns, values at the FLT_MAX and underflow edges) against the engine's lean four-lane operations (spu_fa_lean ... )
 *   under MXCSR round-toward-zero + flush-to-zero, and the compare keys against spu_fcgt_lean / spu_fceq_lean.
 *   test_aud_ops [random pairs per float op = 20000000] */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <omp.h>
#include <immintrin.h>

#include "aud_ops.h"

volatile int g_spu_direct = 1; volatile int g_spu_const_bi = 0; volatile int g_spu_jobrec_mode = 0;
uint8_t g_spu_stack_reset_hint[1024]; uint32_t g_spu_depth_max_pub = 1000;
int g_spu_drain_inline, g_spu_fastch, g_spu_rdch_inline, g_spu_wrch_inline;

static uint64_t mix(uint64_t x) { x ^= x >> 33; x *= 0xff51afd7ed558ccdULL; x ^= x >> 33; x *= 0xc4ceb9fe1a85ec53ULL; x ^= x >> 33; return x; }
static uint32_t special(uint64_t r)
{
    switch (r % 16) {
    case 0: return 0;
    case 1: return 0x80000000u;
    case 2: return 0x7F800000u | (uint32_t)(r >> 8 & 0x807FFFFFu);
    case 3: return 0x7F7FFFFFu - (uint32_t)(r >> 8 & 7);
    case 4: return 0xFF7FFFFFu - (uint32_t)(r >> 8 & 7);
    case 5: return (uint32_t)(r >> 8) & 0x007FFFFFu;
    case 6: return 0x80000000u | ((uint32_t)(r >> 8) & 0x007FFFFFu);
    case 7: return 0x00800000u | ((uint32_t)(r >> 8) & 0x7FFFFFu);
    case 8: return 0x3F800000u + (uint32_t)(r >> 8 & 7);
    case 9: return 0xBF800000u + (uint32_t)(r >> 8 & 7);
    case 10: return 0x7F000000u | ((uint32_t)(r >> 8) & 0x7FFFFFu);
    case 11: return 0xFFFFFFFFu;
    default: return (uint32_t)(r >> 16);
    }
}

int main(int argc, char** argv)
{
    const unsigned long long NF = argc > 1 ? strtoull(argv[1], 0, 0) : 20000000ull;
    _mm_setcsr(0xE040u | 0x1F80u);
    unsigned long long bad = 0;
    static const struct { int k, i8; } combos[] = { { 0, 155 }, { 0, 100 }, { 1, 173 }, { 1, 160 }, { 2, 173 }, { 2, 160 }, { 3, 0 } };
    static const char* const names[4] = { "csflt", "cflts", "cfltu", "frest" };
    for (unsigned c = 0; c < sizeof combos / sizeof combos[0]; c++) {
        const int k = combos[c].k, i8 = combos[c].i8;
        unsigned long long bb = 0;
#pragma omp parallel reduction(+:bb)
        {
            _mm_setcsr(0xE040u | 0x1F80u);
#pragma omp for schedule(static)
            for (long long i = 0; i <= 0xFFFFFFFFLL; i++) {
                const uint32_t x = (uint32_t)i;
                const u128 s = aud_splat(x);
                uint32_t want, got;
                switch (k) {
                case 0: want = spu_csflt(s, i8)._u32[0]; got = aud_csflt(x, i8); break;
                case 1: want = spu_cflts(s, i8)._u32[0]; got = aud_cflts(x, i8); break;
                case 2: want = spu_cfltu(s, i8)._u32[0]; got = aud_cfltu(x, i8); break;
                default: want = spu_frest(s)._u32[0]; got = aud_frest(x); break;
                }
                if (want != got) { if (bb < 3) fprintf(stderr, "%s(%08X, %d): engine %08X, aud %08X\n", names[k], x, i8, want, got); bb++; }
            }
        }
        printf("%-6s i8 %3d: all 2^32 inputs, %llu differ\n", names[k], i8, bb);
        bad += bb;
    }
    /* fi: the interpolation operand a (19 bits used) against estimates */
    {
        unsigned long long bb = 0;
#pragma omp parallel reduction(+:bb)
        {
        _mm_setcsr(0xE040u | 0x1F80u);
#pragma omp for schedule(static)
        for (long long i = 0; i < 400000000LL; i++) {
            const uint64_t r = mix((uint64_t)i + 77);
            const uint32_t a = (i & 3) == 0 ? special(r) : (uint32_t)(r >> 11), est = (i & 1) ? aud_frest(special(r >> 5)) : special(r >> 3);
            const uint32_t want = spu_fi(aud_splat(a), aud_splat(est))._u32[0], got = aud_fi(a, est);
            if (want != got) { if (bb < 3) fprintf(stderr, "fi(%08X, %08X): engine %08X, aud %08X\n", a, est, want, got); bb++; }
        }
        }
        printf("fi: 4e8 pairs (random, frest estimates, edge classes), %llu differ\n", bb);
        bad += bb;
    }
    /* the float operations */
    const char* fnames[8] = { "fa", "fs", "fm", "fma", "fms", "fnms", "fcgt", "fceq" };
    for (int op = 0; op < 8; op++) {
        unsigned long long bb = 0;
#pragma omp parallel reduction(+:bb)
        {
        _mm_setcsr(0xE040u | 0x1F80u);
#pragma omp for schedule(static)
        for (long long i = 0; i < (long long)NF; i++) {
            const uint64_t r = mix((uint64_t)i * 8 + (uint64_t)op + 1000);
            uint32_t x = (i & 1) ? special(r) : (uint32_t)(r >> 8), y = (i & 2) ? special(r >> 3) : (uint32_t)(r >> 20), z = (i & 4) ? special(r >> 5) : (uint32_t)(r >> 29);
            if (i % 5 == 0) { x = 0x3F000000u | (x & 0x00FFFFFFu); y = 0x3F000000u | (y & 0x00FFFFFFu); z = 0x3E000000u | (z & 0x00FFFFFFu); }   /* typical audio range */
            const u128 sx = aud_splat(x), sy = aud_splat(y), sz = aud_splat(z);
            uint32_t want, got;
            switch (op) {
            case 0: want = spu_fa_lean(sx, sy)._u32[0]; got = aud_fa(x, y); break;
            case 1: want = spu_fs_lean(sx, sy)._u32[0]; got = aud_fs(x, y); break;
            case 2: want = spu_fm_lean(sx, sy)._u32[0]; got = aud_fm(x, y); break;
            case 3: want = spu_fma_lean(sx, sy, sz)._u32[0]; got = aud_fma(x, y, z); break;
            case 4: want = spu_fms_lean(sx, sy, sz)._u32[0]; got = aud_fms(x, y, z); break;
            case 5: want = spu_fnms_lean(sx, sy, sz)._u32[0]; got = aud_fnms(x, y, z); break;
            case 6: want = spu_fcgt_lean(sx, sy)._u32[0]; got = aud_fkey(x) > aud_fkey(y) ? ~0u : 0u; break;
            default: want = spu_fceq_lean(sx, sy)._u32[0]; got = aud_flush0(x) == aud_flush0(y) ? ~0u : 0u; break;
            }
            if (want != got) { if (bb < 3) fprintf(stderr, "%s(%08X, %08X, %08X): engine %08X, aud %08X\n", fnames[op], x, y, z, want, got); bb++; }
        }
        }
        printf("%-5s: %llu random operand sets, %llu differ\n", fnames[op], NF, bb);
        bad += bb;
    }
    /* shifts */
    {
        unsigned long long bb = 0;
        for (uint64_t i = 0; i < 4000000ull; i++) {
            const uint32_t x = (uint32_t)mix(i) ; const int sh = (int)(mix(i + 5) % 140) - 70;
            const u128 s = aud_splat(x);
            if (aud_shl(x, sh) != spu_shli(s, sh)._u32[0] || aud_rotm(x, sh) != spu_rotmi(s, sh)._u32[0] || aud_rotma(x, sh) != spu_rotmai(s, sh)._u32[0]) bb++;
        }
        printf("shli / rotmi / rotmai: 4e6 operand sets, shifts -70..69, %llu differ\n", bb);
        bad += bb;
    }
    printf("%s\n", bad ? "RESULT: FAIL" : "RESULT: PASS");
    return bad ? 1 : 0;
}
