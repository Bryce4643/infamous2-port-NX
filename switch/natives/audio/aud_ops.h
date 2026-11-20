/* aud_ops.h -- the integer / compare / conversion operations the generated scalar blocks (blocktool.py gen) use, on one 32-bit word; header only.
 * Each is the engine's definition (engine/runtime/spu/spu_helpers.h) for word 0; the conversions and the reciprocal estimate/interpolation call the
 * engine's own functions on a splatted word (every word equal, so no neighbour word can send the operation to a slower path). Float add/sub/mul/fma
 * are in aud_float.h. The replay tests compare each generated block with the lifted code, so a wrong definition here is a failing test. */
#ifndef AUD_OPS_H
#define AUD_OPS_H
#include <stdint.h>
#include "spu_context.h"
#include "spu_helpers.h"
#include "aud_float.h"

static inline u128 aud_splat(uint32_t v) { u128 r; r._u32[0] = r._u32[1] = r._u32[2] = r._u32[3] = v; return r; }
static inline uint32_t aud_shl(uint32_t a, int sh) { sh &= 0x3F; return sh > 31 ? 0u : a << sh; }                 /* spu_shli */
static inline uint32_t aud_rotm(uint32_t a, int i7) { const int sh = (0 - i7) & 0x3F; return sh > 31 ? 0u : a >> sh; }   /* spu_rotmi */
static inline uint32_t aud_rotma(uint32_t a, int i7)                                                                /* spu_rotmai */
{
    const int sh = (0 - i7) & 0x3F;
    return sh > 31 ? ((int32_t)a < 0 ? ~0u : 0u) : (uint32_t)((int32_t)a >> sh);
}
/* the key of a float word for the signed compare spu_fcgt makes (spu__ln_key): flush, then sign-magnitude -> two's complement order */
static inline int32_t aud_fkey(uint32_t x)
{
    const uint32_t f = aud_flush0(x);
    return (int32_t)(f ^ ((uint32_t)((int32_t)f >> 31) >> 1));
}
/* The conversions and estimates as scalar lane code. The bodies are the engine's lane code, copied (spu_helpers.h: spu_csflt, spu__cfl_lane's
 * callers, spu_frest, spu_fi_exact) or called per lane; test_aud_ops.c compares each with the engine's own function (spu_csflt, spu_cflts,
 * spu_cfltu, spu_frest over all 2^32 inputs, spu_fi over 10^8 random pairs and the edge classes) on this host, and the replay tests compare the
 * whole blocks with the lifted code. */
static inline uint32_t aud_csflt(uint32_t a, int i8)                                  /* spu_csflt, one lane */
{
    /* scale 0 (i8 = 155, what every audio block uses): the integer converted to a float, truncated -- the host conversion under FPCR round-toward-zero
     * (callers have checked aud_fp_ok()); exact for |v| < 2^24, a truncation of the magnitude above it, +0 for 0: test_aud_ops.c compares all 2^32 inputs */
    if (__builtin_expect(i8 == 155, 1)) return aud_f_bits((float)(int32_t)a);
    const int32_t v = (int32_t)a;
    return v ? spu__sf_pack(v < 0 ? 0x80000000u : 0, v < 0 ? 0u - (uint32_t)v : (uint32_t)v, -(155 - (i8 & 0xFF))) : 0;
}
/* spu_cflts / spu_cfltu, one lane: the engine's NEON fast path for scale 0 (i8 = 173) and a finite operand whose product is inside the integer
 * range (truncating conversion of a float: exact, FCVTZS/FCVTZU would give the same), the exact lane function otherwise */
static inline uint32_t aud_cflts(uint32_t a, int i8)
{
    const int scale = 173 - (i8 & 0xFF);
    const uint32_t e = (a >> 23) & 0xFFu;
    if (scale == 0 && e != 0xFFu) {
        if (e == 0) return 0;
        const float f = aud_bits_f(a);
        if (f > -2147483648.0f && f < 2147483648.0f) return (uint32_t)(int32_t)f;
    }
    return spu__cfl_lane(a, scale, 0);
}
static inline uint32_t aud_cfltu(uint32_t a, int i8)
{
    const int scale = 173 - (i8 & 0xFF);
    const uint32_t e = (a >> 23) & 0xFFu;
    if (scale == 0 && e != 0xFFu) {
        if (e == 0) return 0;
        const float f = aud_bits_f(a);
        if (f <= 0.0f) return 0;
        if (f < 4294967296.0f) return (uint32_t)f;
    }
    return spu__cfl_lane(a, scale, 1);
}
static inline uint32_t aud_frest(uint32_t bits)                                       /* spu_frest, one lane */
{
    const uint32_t sign = bits & 0x80000000u, exp = (bits >> 23) & 0xFFu, frac_idx = (bits >> 18) & 0x1Fu;
    const uint32_t rexp = (exp == 0u) ? 255u : (exp >= 253u) ? 0u : (253u - exp);
    return sign | (rexp << 23) | (spu_frest_fraction_lut[frac_idx] & 0x7FFFFFu);
}
static inline uint32_t aud_fi(uint32_t a, uint32_t est_bits)                          /* spu_fi_exact, one lane */
{
    const uint32_t sign = est_bits & 0x80000000u;
    int exp = (int)((est_bits >> 23) & 0xFFu);
    const uint64_t base = (est_bits >> 10) & 0x1FFFu, step = est_bits & 0x3FFu, y = a & 0x7FFFFu;
    if (exp == 0) return 0;
    uint64_t m = ((((uint64_t)1 << 13) | base) << 19) - step * y;
    if (m < ((uint64_t)1 << 32)) {
        m <<= 1;
        if (--exp == 0) return 0;
    }
    return sign | ((uint32_t)exp << 23) | (uint32_t)((m >> 9) & 0x7FFFFFu);
}
#endif
